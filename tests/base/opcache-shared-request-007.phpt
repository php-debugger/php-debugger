--TEST--
Session started mid-request via xdebug_connect_to_client() works with the shared policy
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
/* The spawned PHP enables opcache itself (see ini_options below); all that
 * is needed here is for the extension to be present in the test binary. */
if (!extension_loaded('zend opcache')) { echo 'skip: opcache extension not available'; }
?>
--FILE--
<?php
/* With on_demand_debugging_enabled=1 the statement handler is installed at
 * RINIT, so this covers a mid-request session start under shared generally.
 * It does not exercise EG(no_extensions) being cleared by
 * xdebug_mark_debug_connection_active(): the idle branch that sets that
 * flag requires on_demand off, and from there xdebug_break() and
 * xdebug_connect_to_client() are rejected and start_upon_error has no
 * error callback installed, so no single-request path reaches the clear.
 * The clear only matters in FrankenPHP worker mode, where setup runs once
 * per worker. PHP resets EG(no_extensions) at the start of each ordinary
 * request, including FPM. The FrankenPHP worker tests cover that path. */
require dirname(__FILE__) . '/../debugger/dbgp/dbgpclient.php';

$filename = dirname(__FILE__) . '/opcache-shared-request-007.inc';

$commands = array(
	'stack_get',
	'breakpoint_set -t line -n 8 -- ' . base64_encode('$i == 4'),
	'run',
	// ini_get("opcache.enable") . ":" . (int) opcache_get_status(false)["opcache_enabled"]
	'eval -- aW5pX2dldCgib3BjYWNoZS5lbmFibGUiKSAuICI6IiAuIChpbnQpIG9wY2FjaGVfZ2V0X3N0YXR1cyhmYWxzZSlbIm9wY2FjaGVfZW5hYmxlZCJd',
	'detach',
);

dbgpRunFile( $filename, $commands, array(
	'opcache.enable' => 1,
	'opcache.enable_cli' => 1,
	'xdebug.mode' => 'debug',
	'xdebug.start_with_request' => 'trigger',
	'xdebug.on_demand_debugging_enabled' => 1,
	'xdebug.opcache_policy' => 'shared',
) );
?>
--EXPECTF--
<?xml version="1.0" encoding="iso-8859-1"?>
<init xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" fileuri="file://opcache-shared-request-007.inc" language="PHP" xdebug:language_version="" protocol_version="1.0" appid=""><engine version=""><![CDATA[PHP Debugger]]></engine><author><![CDATA[Derick Rethans]]></author><url><![CDATA[https://xdebug.org]]></url><copyright><![CDATA[Copyright (c) 2002-2099 by Derick Rethans]]></copyright></init>

-> stack_get -i 1
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="stack_get" transaction_id="1"><stack where="worker" level="0" type="file" filename="file://opcache-shared-request-007.inc" lineno="8"></stack><stack where="{main}" level="1" type="file" filename="file://opcache-shared-request-007.inc" lineno="13"></stack></response>

-> breakpoint_set -i 2 -t line -n 8 -- JGkgPT0gNA==
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="breakpoint_set" transaction_id="2" id="{{PID}}0001"></response>

-> run -i 3
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="run" transaction_id="3" status="break" reason="ok"><xdebug:message filename="file://opcache-shared-request-007.inc" lineno="8"></xdebug:message></response>

-> eval -i 4 -- aW5pX2dldCgib3BjYWNoZS5lbmFibGUiKSAuICI6IiAuIChpbnQpIG9wY2FjaGVfZ2V0X3N0YXR1cyhmYWxzZSlbIm9wY2FjaGVfZW5hYmxlZCJd
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="eval" transaction_id="4"><property type="string" size="3" encoding="base64"><![CDATA[MTox]]></property></response>

-> detach -i 5
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="detach" transaction_id="5" status="stopping" reason="ok"></response>
