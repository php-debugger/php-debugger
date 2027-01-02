--TEST--
Ctrl Socket: 'pause' attaches debugger mid-loop and allows stepping
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp; linux; ext-flag control-socket');
?>
--FILE--
<?php
/* With start_with_request=no and control_socket=time, statement_handler_enabled
 * starts false while control-socket polling stays active. A 'pause' command
 * received during dispatch enables statement_handler_enabled and must be
 * observed on that same statement so the IDE connects and can step. */
function readDbgpMessage($conn): ?string
{
	stream_set_timeout($conn, (int) (getenv('DBGP_TIMEOUT') ?: 5));
	while (true) {
		$length = 0;
		while ("\0" !== ($char = fgetc($conn))) {
			if ($char === false || $char < '0' || $char > '9') {
				return null;
			}
			$length = $length * 10 + (int) $char;
		}

		$xml = '';
		while ($length > 0) {
			$chunk = fread($conn, $length);
			if ($chunk === false || $chunk === '') {
				return null;
			}
			$length -= strlen($chunk);
			$xml .= $chunk;
		}

		if (fgetc($conn) !== "\0") {
			return null;
		}

		if (str_contains($xml, '<stream ') || str_contains($xml, '<notify ')) {
			continue;
		}

		return $xml;
	}
}

$server = stream_socket_server('tcp://127.0.0.1:0', $errno, $errstr);
if ($server === false) {
	echo "Failed to open DBGp server socket: {$errstr} ({$errno})\n";
	exit(1);
}

$name = stream_socket_get_name($server, false);
$port = (int) substr($name, strrpos($name, ':') + 1);

$php = getenv('TEST_PHP_EXECUTABLE') ?: PHP_BINARY;
$args = getenv('TEST_PHP_ARGS') ?: '';
$script = realpath(__DIR__ . '/ctrl-socket-pause.inc');

$cmd = 'exec ' . escapeshellarg($php) . ' ' . $args
	. ' -d xdebug.mode=debug'
	. ' -d xdebug.start_with_request=no'
	. ' -d xdebug.on_demand_debugging_enabled=0'
	. ' -d xdebug.control_socket=time'
	. ' -d xdebug.client_host=127.0.0.1'
	. ' -d xdebug.client_port=' . $port
	. ' -d xdebug.path_mapping=off'
	. ' ' . escapeshellarg($script);

$descriptors = [
	0 => ['pipe', 'r'],
	1 => ['pipe', 'w'],
	2 => ['pipe', 'w'],
];

$proc = proc_open($cmd, $descriptors, $pipes, __DIR__);
if (!is_resource($proc)) {
	fclose($server);
	echo "Failed to start target PHP process\n";
	exit(1);
}

$conn = false;
$finished = false;
try {
	$status = proc_get_status($proc);
	$pid = $status['pid'];

	stream_set_timeout($pipes[1], 5);
	if (fgets($pipes[1]) !== "ready\n") {
		throw new RuntimeException('Target did not reach the pause fixture');
	}

	$ctrl = @stream_socket_client("unix://\x00xdebug-ctrl.{$pid}", $cErrno, $cErrstr, 1);
	if ($ctrl === false) {
		throw new RuntimeException("Failed to connect to control socket: {$cErrstr} ({$cErrno})");
	}

	stream_set_write_buffer($ctrl, 0);
	fwrite($ctrl, 'pause');
	// Let even the 100 ms fallback polling interval expire before releasing the target.
	usleep(150000);
	fwrite($pipes[0], "\n");
	stream_set_timeout($ctrl, 5);
	$ctrlResponse = rtrim((string) stream_get_contents($ctrl), "\0");
	fclose($ctrl);

	$pauseOk = preg_match(
		'@<pause success="1"><pid><!\[CDATA\[\d+\]\]></pid><action><!\[CDATA\[IDE Connection Signalled\]\]></action></pause>@',
		$ctrlResponse
	) === 1;
	echo 'pause response: ', $pauseOk ? 'ok' : "unexpected ({$ctrlResponse})", "\n";

	$conn = @stream_socket_accept($server, (int) (getenv('DBGP_TIMEOUT') ?: 5));
	if ($conn === false) {
		throw new RuntimeException('IDE did not receive connection after pause');
	}

	$init = readDbgpMessage($conn);
	$initOk = is_string($init)
		&& str_contains($init, '<init ')
		&& str_contains($init, 'ctrl-socket-pause.inc"')
		&& str_contains($init, 'xdebug:ctrl_socket="xdebug-ctrl.' . $pid . '"');
	echo 'dbgp init: ', $initOk ? 'ok' : "unexpected ({$init})", "\n";

	fwrite($conn, "stack_get -d 0 -i 0\0");
	$stack = readDbgpMessage($conn);
	$atIncrement = is_string($stack)
		&& preg_match('@<stack [^>]*level="0"[^>]* filename="file://[^"]*/ctrl-socket-pause\.inc" lineno="8"@', $stack) === 1;
	echo 'pause at increment: ', $atIncrement ? 'ok' : "unexpected ({$stack})", "\n";

	fwrite($conn, "step_into -i 1\0");
	$step1 = readDbgpMessage($conn);
	$step1Ok = is_string($step1)
		&& preg_match(
			'@command="step_into" transaction_id="1" status="break" reason="ok"><xdebug:message filename="file://[^"]*ctrl-socket-pause\.inc" lineno="(\d+)"@',
			$step1,
			$m1
		) === 1;
	$line1 = $step1Ok ? (int) $m1[1] : 0;
	echo 'step 1: ', ($step1Ok && $line1 >= 2 && $line1 <= 9) ? 'ok' : "unexpected ({$step1})", "\n";

	fwrite($conn, "step_into -i 2\0");
	$step2 = readDbgpMessage($conn);
	$step2Ok = is_string($step2)
		&& preg_match(
			'@command="step_into" transaction_id="2" status="break" reason="ok"><xdebug:message filename="file://[^"]*ctrl-socket-pause\.inc" lineno="(\d+)"@',
			$step2,
			$m2
		) === 1;
	$line2 = $step2Ok ? (int) $m2[1] : 0;
	echo 'step 2: ', ($step2Ok && $line2 >= 2 && $line2 <= 9 && $line2 !== $line1) ? 'ok' : "unexpected ({$step2})", "\n";

	// Let the target finish: 'stop' bails out of the statement handler and leaks there.
	fwrite($conn, "run -i 3\0");
	$run = readDbgpMessage($conn);
	$runOk = is_string($run)
		&& str_contains($run, 'command="run" transaction_id="3" status="stopping" reason="ok"');
	echo 'run: ', $runOk ? 'ok' : "unexpected ({$run})", "\n";
	$finished = true;
} catch (RuntimeException $e) {
	echo $e->getMessage(), "\n";
} finally {
	if (is_resource($conn)) {
		fclose($conn);
	}
	fclose($server);
	fclose($pipes[0]);
	if (!$finished) {
		$info = proc_get_status($proc);
		if ($info['running']) {
			proc_terminate($proc);
		}
	}
	$stderr = stream_get_contents($pipes[2]);
	fclose($pipes[1]);
	fclose($pipes[2]);
	proc_close($proc);
	if ($stderr !== '') {
		echo "stderr: {$stderr}\n";
	}
}
?>
--EXPECT--
pause response: ok
dbgp init: ok
pause at increment: ok
step 1: ok
step 2: ok
run: ok
