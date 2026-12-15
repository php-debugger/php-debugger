--TEST--
Invalid php_debugger.opcache_policy value is rejected and the default is kept
--INI--
php_debugger.opcache_policy=bogus
--FILE--
<?php
var_dump(ini_get('xdebug.opcache_policy'));
var_dump(ini_get('php_debugger.opcache_policy'));
?>
--EXPECTF--
%AInvalid value 'bogus' for php_debugger.opcache_policy. Valid values are 'shared' and 'bypass'%Astring(6) "bypass"
string(6) "bypass"
