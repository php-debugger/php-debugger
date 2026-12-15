--TEST--
Invalid xdebug.opcache_policy value is rejected and the default is kept
--INI--
xdebug.opcache_policy=bogus
--FILE--
<?php
var_dump(ini_get('xdebug.opcache_policy'));
?>
--EXPECTF--
%AInvalid value 'bogus' for xdebug.opcache_policy. Valid values are 'shared' and 'bypass'%Astring(6) "bypass"
