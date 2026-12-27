--TEST--
Xdebug constants retain their values and allow calls to compatibility stubs
--INI--
php_debugger.report_xdebug_module=1
error_reporting=E_ALL
--FILE--
<?php
var_dump(extension_loaded('xdebug'));
$constants = get_defined_constants();
ksort($constants);
foreach ($constants as $name => $value) {
	if (str_starts_with($name, 'XDEBUG_')) {
		echo "$name=$value\n";
	}
}

set_error_handler(function ($errno, $message) {
	echo $message, "\n";
}, E_DEPRECATED);
xdebug_start_code_coverage(XDEBUG_CC_UNUSED | XDEBUG_CC_DEAD_CODE);
?>
--EXPECT--
bool(true)
XDEBUG_CC_BRANCH_CHECK=4
XDEBUG_CC_DEAD_CODE=2
XDEBUG_CC_UNUSED=1
XDEBUG_FILTER_CODE_COVERAGE=256
XDEBUG_FILTER_NONE=0
XDEBUG_FILTER_STACK=512
XDEBUG_FILTER_TRACING=768
XDEBUG_NAMESPACE_EXCLUDE=18
XDEBUG_NAMESPACE_INCLUDE=17
XDEBUG_PATH_EXCLUDE=2
XDEBUG_PATH_INCLUDE=1
XDEBUG_STACK_NO_DESC=1
XDEBUG_TRACE_APPEND=1
XDEBUG_TRACE_COMPUTERIZED=2
XDEBUG_TRACE_FLAMEGRAPH_COST=16
XDEBUG_TRACE_FLAMEGRAPH_MEM=32
XDEBUG_TRACE_HTML=4
XDEBUG_TRACE_NAKED_FILENAME=8
xdebug_start_code_coverage(): xdebug_start_code_coverage() is not available in php-debugger, coverage support has been removed
