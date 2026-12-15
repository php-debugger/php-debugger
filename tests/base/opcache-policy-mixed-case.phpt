--TEST--
Mixed-case xdebug.opcache_policy value is accepted and stored as written
--INI--
xdebug.opcache_policy=Shared
--FILE--
<?php
var_dump(ini_get('xdebug.opcache_policy'));
var_dump(ini_get('xdebug.opcache_policy'));
?>
--EXPECT--
string(6) "Shared"
string(6) "Shared"
