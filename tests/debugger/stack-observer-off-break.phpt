--TEST--
Stack: xdebug_break() in code that was first called while the observer was off
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
?>
--FILE--
<?php
/* 'run' without breakpoints turns the observer off, so the engine does not
 * report the calls of functions that were first called after that */
require 'dbgp/dbgpclient.php';

dbgpRunFile(
	dirname(__FILE__) . '/stack-observer-off.inc',
	[
		'run',
		'stack_get',
		'step_over', 'step_into', 'stack_get', 'context_get',
		'step_out', 'stack_get', 'context_get',
		'step_over', 'stack_get', 'context_get',
		'detach',
	],
	['xdebug.mode' => 'debug', 'xdebug.start_with_request' => 'yes']
);
?>
--EXPECTF--
<?xml version="1.0" encoding="iso-8859-1"?>
<init xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" fileuri="file://stack-observer-off.inc" language="PHP" xdebug:language_version="" protocol_version="1.0" appid=""><engine version=""><![CDATA[PHP Debugger]]></engine><author><![CDATA[Derick Rethans]]></author><url><![CDATA[https://xdebug.org]]></url><copyright><![CDATA[Copyright (c) 2002-2099 by Derick Rethans]]></copyright></init>

-> run -i 1
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="run" transaction_id="1" status="break" reason="ok"><xdebug:message filename="file://stack-observer-off.inc" lineno="12"></xdebug:message></response>

-> stack_get -i 2
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="stack_get" transaction_id="2"><stack where="work" level="0" type="file" filename="file://stack-observer-off.inc" lineno="12"></stack><stack where="{main}" level="1" type="file" filename="file://stack-observer-off.inc" lineno="19"></stack></response>

-> step_over -i 3
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="step_over" transaction_id="3" status="break" reason="ok"><xdebug:message filename="file://stack-observer-off.inc" lineno="13"></xdebug:message></response>

-> step_into -i 4
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="step_into" transaction_id="4" status="break" reason="ok"><xdebug:message filename="file://stack-observer-off.inc" lineno="4"></xdebug:message></response>

-> stack_get -i 5
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="stack_get" transaction_id="5"><stack where="helper" level="0" type="file" filename="file://stack-observer-off.inc" lineno="4"></stack><stack where="work" level="1" type="file" filename="file://stack-observer-off.inc" lineno="13"></stack><stack where="{main}" level="2" type="file" filename="file://stack-observer-off.inc" lineno="19"></stack></response>

-> context_get -i 6
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="context_get" transaction_id="6" context="0"><property name="$double" fullname="$double" type="uninitialized"></property><property name="$value" fullname="$value" type="int"><![CDATA[3]]></property></response>

-> step_out -i 7
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="step_out" transaction_id="7" status="break" reason="ok"><xdebug:message filename="file://stack-observer-off.inc" lineno="4"></xdebug:message></response>

-> stack_get -i 8
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="stack_get" transaction_id="8"><stack where="helper" level="0" type="file" filename="file://stack-observer-off.inc" lineno="4"></stack><stack where="work" level="1" type="file" filename="file://stack-observer-off.inc" lineno="13"></stack><stack where="{main}" level="2" type="file" filename="file://stack-observer-off.inc" lineno="19"></stack></response>

-> context_get -i 9
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="context_get" transaction_id="9" context="0"><property name="$double" fullname="$double" type="uninitialized"></property><property name="$value" fullname="$value" type="int"><![CDATA[3]]></property></response>

-> step_over -i 10
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="step_over" transaction_id="10" status="break" reason="ok"><xdebug:message filename="file://stack-observer-off.inc" lineno="5"></xdebug:message></response>

-> stack_get -i 11
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="stack_get" transaction_id="11"><stack where="helper" level="0" type="file" filename="file://stack-observer-off.inc" lineno="5"></stack><stack where="work" level="1" type="file" filename="file://stack-observer-off.inc" lineno="13"></stack><stack where="{main}" level="2" type="file" filename="file://stack-observer-off.inc" lineno="19"></stack></response>

-> context_get -i 12
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="context_get" transaction_id="12" context="0"><property name="$double" fullname="$double" type="int"><![CDATA[6]]></property><property name="$value" fullname="$value" type="int"><![CDATA[3]]></property></response>

-> detach -i 13
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="detach" transaction_id="13" status="stopping" reason="ok"></response>
