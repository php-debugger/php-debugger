--TEST--
Each failed attempt is logged once, and xdebug_connect_to_client() returns false when no IDE is reached (#142)
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp; !win');
?>
--INI--
xdebug.mode=debug
xdebug.start_with_request=yes
xdebug.on_demand_debugging_enabled=1
xdebug.log={TMPFILE:connection-failure-002.txt}
xdebug.client_host=localhost
xdebug.client_port=9119
xdebug.control_socket=off
--FILE--
<?php
require_once __DIR__ . '/../utils.inc';

$count = function () {
	return substr_count(file_get_contents(getTmpFile('connection-failure-002.txt')), 'WARN: Could not connect to debugging client.');
};

/* The attempt at request start, logged once although the session start at
 * the first statement uses its result again */
echo $count(), "\n";

var_dump(xdebug_connect_to_client(), xdebug_is_debugger_active());
echo $count(), "\n";

var_dump(php_debugger_connect_to_client(), xdebug_is_debugger_active());
echo $count(), "\n";
?>
--CLEAN--
<?php
require_once __DIR__ . '/../utils.inc';
@unlink(getTmpFile('connection-failure-002.txt'));
?>
--EXPECT--
1
bool(false)
bool(false)
2
bool(false)
bool(false)
3
