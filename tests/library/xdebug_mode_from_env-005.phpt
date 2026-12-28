--TEST--
PHP_DEBUGGER_MODE: All removed Xdebug modes are ignored, not rejected (#138)
--INI--
display_errors=0
error_log=
xdebug.mode=off
--ENV--
PHP_DEBUGGER_MODE=develop,coverage,debug,gcstats,profile,trace
--FILE--
<?php
echo join( ',', xdebug_info( 'mode' ) ), "\n";
?>
--EXPECT--
debug
