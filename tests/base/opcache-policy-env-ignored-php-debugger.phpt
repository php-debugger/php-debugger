--TEST--
xdebug.opcache_policy is not accepted through PHP_DEBUGGER_CONFIG
--ENV--
PHP_DEBUGGER_CONFIG=opcache_policy=shared
--FILE--
<?php
var_dump(ini_get('xdebug.opcache_policy'));
?>
--EXPECT--
string(6) "bypass"
