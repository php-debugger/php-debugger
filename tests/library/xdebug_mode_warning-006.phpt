--TEST--
xdebug.mode: An explicit 'off' next to a removed mode turns the debugger off without a warning (#138)
--INI--
display_errors=0
error_log=
xdebug.mode=off,develop
--FILE--
<?php
var_dump( xdebug_info( 'mode' ) );
?>
--EXPECT--
array(0) {
}
