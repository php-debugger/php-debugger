--TEST--
Refused xdebug_break() / xdebug_connect_to_client() log a message naming the alias called, and raise no PHP error (#141)
--INI--
display_errors=1
error_reporting=-1
xdebug.mode=debug
xdebug.start_with_request=no
xdebug.on_demand_debugging_enabled=0
xdebug.log={TMPFILE:php_debugger_aliases_diagnostics.txt}
xdebug.log_level=7
--FILE--
<?php
require __DIR__ . '/../utils.inc';

set_error_handler(function ($no, $str) { echo "error: ", $str, "\n"; return true; });

var_dump(xdebug_break());
var_dump(php_debugger_break());
var_dump(xdebug_connect_to_client());
var_dump(php_debugger_connect_to_client());

/* Only the calls above are under test. On Windows the log file is still open,
 * so @unlink() below fails, and the handler would print that warning too. */
restore_error_handler();

$logFileName = getTmpFile('php_debugger_aliases_diagnostics.txt');
$log = file_get_contents($logFileName);
@unlink($logFileName);

foreach ([
	'xdebug_break() ignored: no active debug session and on-demand debugging is disabled. Set xdebug.on_demand_debugging_enabled=1 to enable mid-request debugging',
	'php_debugger_break() ignored: no active debug session and on-demand debugging is disabled. Set xdebug.on_demand_debugging_enabled=1 to enable mid-request debugging',
	'xdebug_connect_to_client() ignored: on-demand debugging is disabled. Set xdebug.on_demand_debugging_enabled=1 to enable mid-request debugging',
	'php_debugger_connect_to_client() ignored: on-demand debugging is disabled. Set xdebug.on_demand_debugging_enabled=1 to enable mid-request debugging',
] as $message) {
	/* The leading "INFO: " keeps xdebug_break() from also matching php_debugger_break() */
	echo substr_count($log, 'INFO: ' . $message), "\n";
}
?>
--EXPECT--
bool(false)
bool(false)
bool(false)
bool(false)
1
1
1
1
