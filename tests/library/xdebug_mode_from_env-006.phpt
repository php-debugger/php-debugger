--TEST--
XDEBUG_MODE: Only removed modes in the environment variable are ignored, with a warning, and xdebug.mode applies (#138)
--INI--
display_errors=0
error_log=
xdebug.mode=debug
--ENV--
XDEBUG_MODE=coverage
--FILE--
<?php
echo join( ',', xdebug_info( 'mode' ) ), "\n";
?>
--EXPECT--
Xdebug: [Config] Mode 'coverage' set for the 'XDEBUG_MODE' environment variable names only modes that PHP Debugger does not support (develop, coverage, gcstats, profile, trace), fall back to the 'xdebug.mode' / 'php_debugger.mode' configuration setting
debug
