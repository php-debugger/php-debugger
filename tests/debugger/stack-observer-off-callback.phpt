--TEST--
Stack: stepping through callbacks and destructors that were first called while the observer was off
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
?>
--FILE--
<?php
/* 'run' without breakpoints turns the observer off, so the engine does not
 * report the calls of functions that were first called after that. array_map()
 * makes all its calls from the same place, as does the end of a function that
 * destroys several objects, but each of them is a call of its own. */
require 'dbgp/dbgpclient.php';

ob_start();
dbgpRunFile(
	dirname(__FILE__) . '/stack-observer-off-callback.inc',
	[
		'run',
		'step_into', 'stack_get', 'context_get',
		'step_out', 'stack_get', 'context_get',
		'step_over', 'stack_get', 'context_get',
		'step_out', 'stack_get', 'context_get',
		'step_out', 'stack_get',
		'step_into', 'stack_get', 'context_get',
		'step_out', 'stack_get', 'context_get',
		'step_out', 'stack_get',
		'step_into', 'step_over', 'step_over', 'step_over',
		'step_out', 'stack_get', 'context_get',
		'step_out', 'stack_get', 'context_get',
		'step_out', 'stack_get', 'context_get',
		'step_out', 'stack_get',
		'detach',
	],
	['xdebug.mode' => 'debug', 'xdebug.start_with_request' => 'yes', 'opcache.enable_cli' => 0]
);

/* Only the frames and the variables matter */
foreach (preg_split('@^-> @m', ob_get_clean()) as $i => $exchange) {
	if ($i === 0) {
		continue;
	}
	[$command, $response] = explode("\n", $exchange, 2);
	preg_match_all('@ where="([^"]+)".* lineno="(\d+)"@U', $response, $frames, PREG_SET_ORDER);
	preg_match_all('@<property name="([^"]+)"[^>]*>(?:<!\[CDATA\[([^]]*)\]\]>)?@', $response, $properties, PREG_SET_ORDER);
	preg_match('@<xdebug:message .*lineno="(\d+)"@', $response, $line);
	echo preg_replace('@ -i \d+@', '', $command), ': ',
		$line ? "line $line[1]" : '',
		preg_replace('@{closure:[^}]+}@', '{closure}', html_entity_decode(implode(' < ', array_map(fn($frame) => "$frame[1]:$frame[2]", $frames)))),
		implode(' ', array_map(fn($property) => $property[1] . (isset($property[2]) ? "=$property[2]" : ''), $properties)), "\n";
}
?>
--EXPECT--
run: line 34
step_into: line 20
stack_get: cb:20 < array_map:34 < work:34 < {main}:42
context_get: $double $value=1
step_out: line 20
stack_get: cb:20 < array_map:34 < work:34 < {main}:42
context_get: $double $value=2
step_over: line 21
stack_get: cb:21 < array_map:34 < work:34 < {main}:42
context_get: $double=4 $value=2
step_out: line 20
stack_get: cb:20 < array_map:34 < work:34 < {main}:42
context_get: $double $value=3
step_out: line 35
stack_get: work:35 < {main}:42
step_into: line 35
stack_get: {closure}:35 < array_map:35 < work:35 < {main}:42
context_get: $value=1
step_out: line 35
stack_get: {closure}:35 < array_map:35 < work:35 < {main}:42
context_get: $value=2
step_out: line 36
stack_get: work:36 < {main}:42
step_into: line 26
step_over: line 27
step_over: line 28
step_over: line 29
step_out: line 10
stack_get: Item->__destruct:10 < work:36 < {main}:42
context_get: $inDestruct $this id=1
step_out: line 10
stack_get: Item->__destruct:10 < work:36 < {main}:42
context_get: $inDestruct $this id=2
step_out: line 10
stack_get: Item->__destruct:10 < work:36 < {main}:42
context_get: $inDestruct $this id=3
step_out: line 37
stack_get: work:37 < {main}:42
detach:
