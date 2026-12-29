--TEST--
xdebug.mode: A prefix of 'debug' is rejected, not matched to 'debug'
--INI--
display_errors=0
error_log=
xdebug.mode=deb
--FILE--
<?php
?>
--EXPECTF--
Xdebug: [Config] Invalid mode 'deb' set for the 'xdebug.mode' / 'php_debugger.mode' configuration setting (See: http%sdocs/errors#CFG-C-MODE)
