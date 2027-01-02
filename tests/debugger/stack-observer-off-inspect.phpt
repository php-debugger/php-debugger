--TEST--
Stack: inspecting variables runs a method that was first called while the observer was off
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
?>
--FILE--
<?php
/* 'run' without breakpoints turns the observer off, so the engine does not
 * report the calls of __debugInfo(), which is called after that. Showing $info
 * calls it again, on top of the stack that the IDE is looking at. */
require 'dbgp/dbgpclient.php';

ob_start();
dbgpRunFile(
	dirname(__FILE__) . '/stack-observer-off-inspect.inc',
	[
		'run',
		'breakpoint_set -t exception -x *',
		'run',
		'stack_get', 'context_get', 'stack_get', 'context_get',
		'property_get -n $info', 'stack_get',
		'step_over', 'stack_get', 'context_get', 'stack_get',
		'step_out', 'stack_get',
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
		implode(' < ', array_map(fn($frame) => "$frame[1]:$frame[2]", $frames)),
		implode(' ', $properties[1]), "\n";
}
?>
--EXPECT--
run: line 24
breakpoint_set -t exception -x *: 
run: line 14
stack_get: work:14 < {main}:24
context_get: $inWork $info size $undefined
stack_get: work:14 < {main}:24
context_get: $inWork $info size $undefined
property_get -n $info: $info size
stack_get: work:14 < {main}:24
step_over: line 15
stack_get: work:15 < {main}:24
context_get: $inWork $info size $undefined
stack_get: work:15 < {main}:24
step_out: line 25
stack_get: {main}:25
detach:
