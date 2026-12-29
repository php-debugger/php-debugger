--TEST--
Both header functions return the headers sent in CLI
--INI--
xdebug.mode=debug
--FILE--
<?php
header('X-Test: first');
header('X-Test: second', false);
$headers = xdebug_get_headers();
var_dump(php_debugger_get_headers() === $headers);
print_r($headers);
?>
--EXPECT--
bool(true)
Array
(
    [0] => X-Test: first
    [1] => X-Test: second
)
