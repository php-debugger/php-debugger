--TEST--
A failed connection at request start is logged to xdebug.log, without on-demand debugging (#142)
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp; !win');
?>
--INI--
xdebug.mode=debug
xdebug.start_with_request=yes
xdebug.on_demand_debugging_enabled=0
xdebug.log={TMPFILE:connection-failure-001.txt}
xdebug.client_host=localhost
xdebug.client_port=9119
xdebug.control_socket=off
--FILE--
<?php
require_once __DIR__ . '/../utils.inc';

echo "hi\n";

/* No IDE is listening, so the observer is switched off at request start and
 * no later attempt is made: this attempt is the only one, and the only place
 * that can report it. */
echo substr_count(file_get_contents(getTmpFile('connection-failure-001.txt')), 'WARN: Could not connect to debugging client. Tried: localhost:9119 (through xdebug.client_host/xdebug.client_port).'), "\n";
?>
--CLEAN--
<?php
require_once __DIR__ . '/../utils.inc';
@unlink(getTmpFile('connection-failure-001.txt'));
?>
--EXPECT--
hi
1
