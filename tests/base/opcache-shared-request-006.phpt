--TEST--
Shared policy falls back to bypass when OPcache is not enabled for the request
--EXTENSIONS--
opcache
--INI--
opcache.enable=1
opcache.enable_cli=0
xdebug.mode=debug
xdebug.start_with_request=no
xdebug.opcache_policy=shared
xdebug.on_demand_debugging_enabled=1
--FILE--
<?php
var_dump(ini_get('opcache.enable'));
?>
--EXPECT--
string(1) "0"
