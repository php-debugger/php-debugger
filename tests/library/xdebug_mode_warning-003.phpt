--TEST--
xdebug.mode: Only removed Xdebug modes fall back to 'debug', with a warning (#138)
--INI--
display_errors=0
error_log=
xdebug.mode=develop,profile
--FILE--
<?php
echo join( ',', xdebug_info( 'mode' ) ), "\n";
?>
--EXPECT--
Xdebug: [Config] Mode 'develop,profile' set for the 'xdebug.mode' / 'php_debugger.mode' configuration setting names only modes that PHP Debugger does not support (develop, coverage, gcstats, profile, trace), fall back to 'debug'
debug
