--TEST--
Starting Debugger: start_upon_error=yes, with an error raised while no code is running
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('!win; PHP >= 8.4; dbgp');
?>
--FILE--
<?php
/* The first request is debugged, which installs the error callback for the
 * whole process. The IDE is gone for the later requests. Their errors come
 * from compiling the main script, when no code is running, and from reading
 * the request body, when there is no stack yet either. That one is about too
 * many variables, as from PHP 8.6 on the built-in server answers a body larger
 * than post_max_size without starting a request. */
function freePort(): int
{
	$socket = stream_socket_server('tcp://127.0.0.1:0');
	$name = stream_socket_get_name($socket, false);
	fclose($socket);

	return (int) substr(strrchr($name, ':'), 1);
}

function request(int $port, string $uri, string $body = '')
{
	$conn = stream_socket_client("tcp://127.0.0.1:$port");
	stream_set_timeout($conn, 10);
	fwrite($conn, ($body ? 'POST' : 'GET') . " $uri HTTP/1.0\r\n"
		. ($body ? "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " . strlen($body) . "\r\n" : '')
		. "\r\n$body");

	return $conn;
}

function body($conn): string
{
	return explode("\r\n\r\n", stream_get_contents($conn), 2)[1] ?? 'no response';
}

$dir = sys_get_temp_dir() . '/start_upon_error_no_code_running-' . getmypid();
mkdir($dir);
file_put_contents("$dir/clean.php", '<?php echo "ran";');
file_put_contents("$dir/deprecated.php", '<?php function f(int $a = null) {} echo "ran";');
file_put_contents("$dir/warning.php", '<?php echo $undefined, "ran";');

$httpPort = freePort();
$dbgpPort = freePort();

/* The server starts before the listener is opened, as it would inherit it */
$server = proc_open(
	'exec ' . getenv('TEST_PHP_EXECUTABLE') . ' ' . getenv('TEST_PHP_ARGS')
	. ' -d xdebug.mode=debug -d xdebug.start_with_request=trigger -d xdebug.start_upon_error=yes'
	. " -d xdebug.client_host=127.0.0.1 -d xdebug.client_port=$dbgpPort"
	. " -d display_errors=0 -d max_input_vars=10 -S 127.0.0.1:$httpPort -t " . escapeshellarg($dir),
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
echo "debugged:        ", body($conn), "\n";
fclose($ide);

echo "compile error:   ", body(request($httpPort, '/deprecated.php')), "\n";
echo "too many fields: ", body(request($httpPort, '/clean.php', str_repeat('a=1&', 50))), "\n";
/* With an IDE listening again, the session must name the script of its own
 * request. The requests have no trigger, so the observer is off. */
$listener = stream_socket_server("tcp://127.0.0.1:$dbgpPort");
foreach (['/deprecated.php', '/warning.php'] as $uri) {
	$conn = request($httpPort, $uri);
	$ide = stream_socket_accept($listener, 10);
	stream_get_line($ide, 65536, "\0");
	preg_match('@fileuri="[^"]*(/[^"]*)"@', stream_get_line($ide, 65536, "\0"), $match);
	fwrite($ide, "detach -i 1\0");
	echo "session for:     ", $match[1], ", ", body($conn), "\n";
	fclose($ide);
}

/* An error from before the request has started does not start a session */
echo "too many fields: ", body(request($httpPort, '/clean.php', str_repeat('a=1&', 50))), ", ";
echo @stream_socket_accept($listener, 0.2) ? "session" : "no session", "\n";
fclose($listener);

echo "server running:  ", var_export(proc_get_status($server)['running'], true), "\n";

proc_terminate($server);
proc_close($server);
unlink("$dir/clean.php");
unlink("$dir/deprecated.php");
unlink("$dir/warning.php");
rmdir($dir);
?>
--EXPECT--
debugged:        ran
compile error:   ran
too many fields: ran
session for:     /deprecated.php, ran
session for:     /warning.php, ran
too many fields: ran, no session
server running:  true
