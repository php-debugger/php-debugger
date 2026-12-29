--TEST--
A failed connection is not written to PHP's error log, at request start or from xdebug_connect_to_client() (#142)
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp; !win');
?>
--INI--
display_errors=1
error_reporting=-1
log_errors=1
error_log={TMPFILE:connection-failure-003.txt}
xdebug.mode=debug
xdebug.start_with_request=yes
xdebug.on_demand_debugging_enabled=1
xdebug.log=
xdebug.client_host=localhost
xdebug.client_port=9119
xdebug.control_socket=off
--FILE--
<?php
require_once __DIR__ . '/../utils.inc';

var_dump(xdebug_connect_to_client());

$log = @file_get_contents(getTmpFile('connection-failure-003.txt'));
echo substr_count((string) $log, 'Could not connect to debugging client'), "\n";
?>
--CLEAN--
<?php
require_once __DIR__ . '/../utils.inc';
@unlink(getTmpFile('connection-failure-003.txt'));
?>
--EXPECT--
bool(false)
0
