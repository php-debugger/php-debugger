--TEST--
Starting Debugger: triggers with an array as value are ignored
--INI--
xdebug.mode=debug
xdebug.start_with_request=trigger
xdebug.client_port=9172
xdebug.log={TMPFILE:start_with_request_trigger_array_value.txt}
xdebug.log_level=10
display_errors=1
html_errors=0
--GET--
XDEBUG_SESSION_START[]=one&XDEBUG_TRIGGER[]=two
--FILE--
<?php
require_once __DIR__ . '/../utils.inc';

var_dump($_GET);

$log = file_get_contents(getTmpFile('start_with_request_trigger_array_value.txt'));

var_dump(str_contains($log, 'so not activating'));
var_dump(str_contains($log, 'Connecting to'));

// Warns on Windows, where the log file is still open
unlink(getTmpFile('start_with_request_trigger_array_value.txt'));
?>
--EXPECTF--
array(2) {
  ["XDEBUG_SESSION_START"]=>
  array(1) {
    [0]=>
    string(3) "one"
  }
  ["XDEBUG_TRIGGER"]=>
  array(1) {
    [0]=>
    string(3) "two"
  }
}
bool(true)
bool(false)%A
