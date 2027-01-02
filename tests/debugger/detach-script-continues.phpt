--TEST--
DBGp: the script runs to its end after 'detach', without stopping at the breakpoints that were set
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
?>
--FILE--
<?php
/* 'detach' frees the breakpoints while its command is still being handled.
 * Using them after that only stops the script in a build with ASAN. */
require 'dbgp/dbgpclient.php';

ob_start();
dbgpRunFile(
	dirname(__FILE__) . '/detach-script-continues.inc',
	[
		'step_into',
		'breakpoint_set -t line -n 10',
		'breakpoint_set -t call -m work',
		'breakpoint_set -t exception -x *',
		'detach',
	],
	['xdebug.mode' => 'debug', 'xdebug.start_with_request' => 'yes'],
	['show-stdout' => true]
);
$output = ob_get_clean();

echo substr_count($output, 'command="breakpoint_set"'), " breakpoints\n";
echo substr_count($output, 'status="break"'), " break\n";
echo ltrim(strstr($output, "\nran\n") ?: 'the script did not finish');
?>
--EXPECT--
3 breakpoints
1 break
ran
after detach
