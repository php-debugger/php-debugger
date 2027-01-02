--TEST--
Stack: no new session starts by itself after the IDE has disconnected inside a fiber
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('!win; dbgp');
?>
--FILE--
<?php
/* xdebug_break() resumes the session inside the fiber, which drops the frames
 * of the main program. The first call after the fiber must not be taken for
 * the first call of the request, which is the one that starts a session. */
function read($ide): string
{
	stream_get_line($ide, 65536, "\0");

	return (string) stream_get_line($ide, 65536, "\0");
}

$listener = stream_socket_server('tcp://127.0.0.1:0');
$dbgpPort = (int) substr(strrchr(stream_socket_get_name($listener, false), ':'), 1);

$php = proc_open(
	'exec ' . getenv('TEST_PHP_EXECUTABLE') . ' ' . getenv('TEST_PHP_ARGS')
	. ' -d xdebug.mode=debug -d xdebug.start_with_request=yes'
	. " -d xdebug.client_host=127.0.0.1 -d xdebug.client_port=$dbgpPort"
	. ' -d opcache.enable_cli=0 ' . escapeshellarg(__DIR__ . '/stack-observer-off-fiber-disconnect.inc'),
	[1 => ['pipe', 'w'], 2 => ['file', '/dev/null', 'w']],
	$pipes
);

$ide = stream_socket_accept($listener, 10);
stream_set_timeout($ide, 10);
read($ide);
fwrite($ide, "run -i 1\0");
preg_match('@ status="(\w+)".* lineno="(\d+)"@s', read($ide), $match);
echo "session 1: ", $match[1] ?? 'no stop', " at line ", $match[2] ?? '?', "\n";
fclose($ide);

/* Ends when the script connects again, or when it has finished */
$read = [$listener, $pipes[1]];
$write = $except = null;
stream_select($read, $write, $except, 10);
if (in_array($listener, $read, true)) {
	echo "session 2\n";
	fclose(stream_socket_accept($listener, 0));
}
fclose($listener);

echo stream_get_contents($pipes[1]), "\n";
proc_close($php);
?>
--EXPECT--
session 1: break at line 5
ran
