--TEST--
Stack: start_upon_error=yes starts a session in code that was first called while the observer was off
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('!win; dbgp');
?>
--FILE--
<?php
/* The first request is debugged, which installs the error callback for the
 * whole process. The second one has no trigger, so the observer is off until
 * the warning starts a session, and the engine does not report the calls of
 * the functions that were first called before that. OPcache is off, as its
 * optimizer removes variables. */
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
	stream_set_timeout($conn, 10);
	fwrite($conn, "GET $uri HTTP/1.0\r\n\r\n");

	return $conn;
}

function body($conn): string
{
	return explode("\r\n\r\n", stream_get_contents($conn), 2)[1] ?? 'no response';
}

function read($ide): string
{
	stream_get_line($ide, 65536, "\0");

	return (string) stream_get_line($ide, 65536, "\0");
}

function command($ide, string $command): string
{
	static $id = 0;

	fwrite($ide, "$command -i " . ++$id . "\0");

	return read($ide);
}

function show($ide, string $command)
{
	if ($command !== '') {
		preg_match('@ status="(\w+)"@', command($ide, $command), $status);
		if ($status[1] !== 'break') {
			echo str_pad($command, 10), $status[1], "\n";
			return;
		}
	}
	preg_match_all('@ where="([^"]+)".* lineno="(\d+)"@U', command($ide, 'stack_get'), $frames, PREG_SET_ORDER);
	preg_match_all('@<property name="([^"]+)"@', command($ide, 'context_get'), $variables);
	echo str_pad($command ?: 'error', 10),
		implode(' < ', array_map(fn($frame) => "$frame[1]:$frame[2]", $frames)),
		' [', implode(' ', $variables[1]), "]\n";
}

$dir = sys_get_temp_dir() . '/stack-observer-off-error-' . getmypid();
mkdir($dir);
file_put_contents("$dir/clean.php", '<?php echo "ran";');
file_put_contents("$dir/error.php", <<<'CODE'
<?php
function helper($value)
{
	return $value;
}
function fail()
{
	$inFail = helper(1);
	trigger_error("boom", E_USER_WARNING);
	$inFail = helper(2) +
		helper(3);
	return $inFail;
}
$main = fail();
$main = helper($main);
echo "ran";
CODE);

$httpPort = freePort();
$dbgpPort = freePort();

/* The server starts before the listener is opened, as it would inherit it */
$server = proc_open(
	'exec ' . getenv('TEST_PHP_EXECUTABLE') . ' ' . getenv('TEST_PHP_ARGS')
	. ' -d xdebug.mode=debug -d xdebug.start_with_request=trigger -d xdebug.start_upon_error=yes'
	. " -d xdebug.client_host=127.0.0.1 -d xdebug.client_port=$dbgpPort"
	. " -d opcache.enable=0 -d display_errors=0 -S 127.0.0.1:$httpPort -t " . escapeshellarg($dir),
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
fwrite($ide, "detach -i 1\0");
echo "debugged: ", body($conn), "\n";
fclose($ide);

foreach ([
	['step_out', 'step_into', 'step_out', 'step_out', 'step_out', 'step_into', 'step_out', 'run'],
	['step_over', 'step_over', 'step_over', 'step_over', 'run'],
] as $commands) {
	$conn = request($httpPort, '/error.php');
	$ide = stream_socket_accept($listener, 10);
	stream_set_timeout($ide, 10);
	read($ide);
	echo "\n";
	show($ide, '');
	foreach ($commands as $command) {
		show($ide, $command);
	}
	fclose($ide);
	echo body($conn), "\n";
}
fclose($listener);

proc_terminate($server);
proc_close($server);
unlink("$dir/clean.php");
unlink("$dir/error.php");
rmdir($dir);
?>
--EXPECT--
debugged: ran

error     trigger_error:9 < fail:9 < {main}:14 []
step_out  fail:10 < {main}:14 [$inFail]
step_into helper:4 < fail:10 < {main}:14 [$value]
step_out  helper:4 < fail:11 < {main}:14 [$value]
step_out  fail:12 < {main}:14 [$inFail]
step_out  {main}:15 [$main]
step_into helper:4 < {main}:15 [$value]
step_out  {main}:16 [$main]
run       stopping
ran

error     trigger_error:9 < fail:9 < {main}:14 []
step_over fail:10 < {main}:14 [$inFail]
step_over fail:12 < {main}:14 [$inFail]
step_over {main}:15 [$main]
step_over {main}:16 [$main]
run       stopping
ran
