--TEST--
Mixed-case php_debugger.opcache_policy value is accepted and stored as written
--INI--
php_debugger.opcache_policy=BYPASS
--FILE--
<?php
var_dump(ini_get('php_debugger.opcache_policy'));
var_dump(ini_get('xdebug.opcache_policy'));
var_dump(ini_get('php_debugger.opcache_policy'));
?>
--EXPECT--
string(6) "BYPASS"
string(6) "BYPASS"
string(6) "BYPASS"
