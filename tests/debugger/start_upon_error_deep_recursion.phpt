--TEST--
Starting Debugger: start_upon_error=yes, with an error raised when the C stack is almost used up
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('!win; PHP >= 8.3; dbgp');
?>
--FILE--
<?php
/* The first request is debugged, which installs the error callback for the
 * whole process. The later ones have no trigger, so the observer is off, and
 * PHP stops their endless recursion when there is little C stack left. Starting
 * a session then must not need C stack for each of the running calls. */
function freePort(): int
{
	$socket = stream_socket_server('tcp://127.0.0.1:0');
	$name = stream_socket_get_name($socket, false);
	fclose($socket);

	return (int) substr(strrchr($name, ':'), 1);
}

function request(int $port, string $uri)
{
	$conn = stream_socket_client("tcp://127.0.0.1:$port");
	stream_set_timeout($conn, 30);
	fwrite($conn, "GET $uri HTTP/1.0\r\n\r\n");

	return $conn;
}

function body($conn): string
{
	return explode("\r\n\r\n", stream_get_contents($conn), 2)[1] ?? 'no response';
}

function read($ide): string
{
	$length = (int) stream_get_line($ide, 65536, "\0");

	return (string) stream_get_contents($ide, $length + 1);
}

function command($ide, string $command): string
{
	static $id = 0;

	fwrite($ide, "$command -i " . ++$id . "\0");

	return read($ide);
}

$dir = sys_get_temp_dir() . '/start_upon_error_deep_recursion-' . getmypid();
mkdir($dir);
file_put_contents("$dir/clean.php", '<?php echo "ran";');
file_put_contents("$dir/recursion.php", <<<'CODE'
<?php
function recurse($depth)
{
	$GLOBALS['depth'] = $depth;
	return recurse($depth + 1);
}
try {
	recurse(1);
} catch (Error $e) {
	echo preg_replace('@ of .*@', '', $e->getMessage()), ", ", $depth > 1000 ? "deep" : "only $depth calls";
}
CODE);

$httpPort = freePort();
$dbgpPort = freePort();

/* The server starts before the listener is opened, as it would inherit it. A
 * smaller C stack makes the recursion end sooner. */
$server = proc_open(
	'ulimit -s 4096; exec ' . getenv('TEST_PHP_EXECUTABLE') . ' ' . getenv('TEST_PHP_ARGS')
	. ' -d xdebug.mode=debug -d xdebug.start_with_request=trigger -d xdebug.start_upon_error=yes'
	. " -d xdebug.client_host=127.0.0.1 -d xdebug.client_port=$dbgpPort"
	. " -d opcache.enable=0 -d memory_limit=-1 -d display_errors=0 -S 127.0.0.1:$httpPort -t " . escapeshellarg($dir),
	[1 => ['file', '/dev/null', 'w'], 2 => ['file', '/dev/null', 'w']],
	$pipes
);
for ($i = 0; $i < 100 && !($conn = @stream_socket_client("tcp://127.0.0.1:$httpPort")); $i++) {
	usleep(50000);
}
fclose($conn);

$listener = stream_socket_server("tcp://127.0.0.1:$dbgpPort");
$conn = request($httpPort, '/clean.php?XDEBUG_TRIGGER=1');
$ide = stream_socket_accept($listener, 10);
fclose($listener);
fwrite($ide, "detach -i 1\0");
echo "debugged:   ", body($conn), "\n";
fclose($ide);

echo "no IDE:     ", body(request($httpPort, '/recursion.php')), "\n";
echo "still runs: ", body(request($httpPort, '/clean.php')), "\n";

$listener = stream_socket_server("tcp://127.0.0.1:$dbgpPort");
$conn = request($httpPort, '/recursion.php');
if (!($ide = @stream_socket_accept($listener, 10))) {
	exit("no session\n");
}
stream_set_timeout($ide, 30);
read($ide);
preg_match('@ depth="(\d+)"@', command($ide, 'stack_depth'), $depth);
preg_match_all('@<stack where="([^"]+)"@', command($ide, 'stack_get'), $frames);
echo "session:    ", $frames[1][0], " < ... < ", end($frames[1]), ", ",
	$depth[1] > 1000 ? "deep" : "only $depth[1] frames", ", ",
	count($frames[1]) == $depth[1] ? "complete" : "incomplete", "\n";
fwrite($ide, "detach -i 100\0");
echo "with IDE:   ", body($conn), "\n";
fclose($ide);
fclose($listener);

echo "still runs: ", body(request($httpPort, '/clean.php')), "\n";

proc_terminate($server);
proc_close($server);
?>
--CLEAN--
<?php
foreach (glob(sys_get_temp_dir() . '/start_upon_error_deep_recursion-*') as $dir) {
	@unlink("$dir/clean.php");
	@unlink("$dir/recursion.php");
	@rmdir($dir);
}
?>
--EXPECT--
debugged:   ran
no IDE:     Maximum call stack size, deep
still runs: ran
session:    recurse < ... < {main}, deep, complete
with IDE:   Maximum call stack size, deep
still runs: ran
