--TEST--
xdebug.mode: A prefix of a mode name is rejected, not matched to the mode
--INI--
display_errors=0
error_log=
xdebug.mode=debug,t
--FILE--
<?php
?>
--EXPECTF--
Xdebug: [Config] Invalid mode 'debug,t' set for the 'xdebug.mode' / 'php_debugger.mode' configuration setting (See: http%sdocs/errors#CFG-C-MODE)
