--TEST--
report_xdebug_module: the module alias reports an Xdebug 3 version, php_debugger its own
--INI--
php_debugger.report_xdebug_module=1
--FILE--
<?php
var_dump(phpversion('xdebug'));
var_dump(version_compare(phpversion('xdebug'), '3.0', '>='));
var_dump(phpversion('php_debugger') === (new ReflectionZendExtension('PHP Debugger'))->getVersion());
var_dump(phpversion('php_debugger') === phpversion('xdebug'));
?>
--EXPECTF--
string(%d) "3.%s"
bool(true)
bool(true)
bool(false)
