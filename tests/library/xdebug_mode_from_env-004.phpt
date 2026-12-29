--TEST--
XDEBUG_MODE: Modes removed from this fork (such as 'develop') are ignored, not rejected (#138)
--INI--
display_errors=0
error_log=
xdebug.mode=off
--ENV--
XDEBUG_MODE=debug,develop
--FILE--
<?php
echo join( ',', xdebug_info( 'mode' ) ), "\n";
?>
--EXPECT--
debug
