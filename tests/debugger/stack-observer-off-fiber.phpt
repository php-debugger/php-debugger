--TEST--
Stack: a session that starts inside a fiber does not show the code that started the fiber
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
?>
--FILE--
<?php
/* 'run' without breakpoints turns the observer off, so xdebug_break() rebuilds
 * the stack inside the fiber. starter() has returned by the time that other()
 * resumes the fiber, so its frame must not be there any more. */
require 'dbgp/dbgpclient.php';

ob_start();
dbgpRunFile(
	dirname(__FILE__) . '/stack-observer-off-fiber.inc',
	[
		'run',
		'stack_get', 'context_get', 'context_get -d 1', 'context_get -d 2',
		'breakpoint_set -t line -n 22',
		'breakpoint_set -t line -n 28',
		'breakpoint_set -t line -n 29',
		'run', 'stack_get', 'context_get', 'context_get -d 1',
		'run', 'stack_get', 'context_get', 'context_get -d 1', 'context_get -d 2',
		'step_into', 'stack_get', 'context_get', 'context_get -d 1', 'context_get -d 2',
		'step_into', 'stack_get', 'context_get', 'context_get -d 1', 'context_get -d 2',
		'run', 'stack_get', 'context_get', 'context_get -d 1',
		'step_out', 'stack_get', 'context_get',
		'detach',
	],
	['xdebug.mode' => 'debug', 'xdebug.start_with_request' => 'yes', 'opcache.enable_cli' => 0]
);

/* Only the frames and the names of the variables matter */
foreach (preg_split('@^-> @m', ob_get_clean()) as $i => $exchange) {
	if ($i === 0) {
		continue;
	}
	[$command, $response] = explode("\n", $exchange, 2);
	preg_match_all('@ where="([^"]+)".* lineno="(\d+)"@U', $response, $frames, PREG_SET_ORDER);
	preg_match_all('@<property name="([^"]+)"@', $response, $properties);
	preg_match('@<xdebug:message .*lineno="(\d+)"@', $response, $line);
	echo preg_replace('@ -i \d+@', '', $command), ': ',
		$line ? "line $line[1]" : '',
		preg_replace('@{fiber:\w+}@', '{fiber}', implode(' < ', array_map(fn($frame) => "$frame[1]:$frame[2]", $frames))),
		preg_match('@<error@', $response) ? 'error' : '',
		implode(' ', $properties[1]), "\n";
}
?>
--EXPECT--
run: line 12
stack_get: work:12 < {fiber}:21
context_get: $inWork $received
context_get -d 1: 
context_get -d 2: error
breakpoint_set -t line -n 22: 
breakpoint_set -t line -n 28: 
breakpoint_set -t line -n 29: 
run: line 22
stack_get: starter:22 < {main}:33
context_get: $fiber $inStarter
context_get -d 1: $done $fiber $resumed $started
run: line 28
stack_get: other:28 < {main}:34
context_get: $fiber $inOther
context_get -d 1: $done $fiber $resumed $started
context_get -d 2: error
step_into: line 14
stack_get: work:14 < {fiber}:21
context_get: $inWork $received
context_get -d 1: 
context_get -d 2: error
step_into: line 4
stack_get: inner:4 < work:14 < {fiber}:21
context_get: $inInner $value
context_get -d 1: $inWork $received
context_get -d 2: 
run: line 29
stack_get: other:29 < {main}:34
context_get: $fiber $inOther
context_get -d 1: $done $fiber $resumed $started
step_out: line 35
stack_get: {main}:35
context_get: $done $fiber $resumed $started
detach:
