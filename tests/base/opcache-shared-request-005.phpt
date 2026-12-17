--TEST--
Breakpoints bind in an opcache-cached file with the shared policy
--SKIPIF--
<?php
require __DIR__ . '/../utils.inc';
check_reqs('dbgp');
if (!extension_loaded('zend opcache')) { echo 'skip: opcache extension not available'; }
?>
--FILE--
<?php
require dirname(__FILE__) . '/../debugger/dbgp/dbgpclient.php';

$filename = dirname(__FILE__) . '/opcache-shared-request-005.inc';
$cacheDir = getTmpFile( 'opcache-shared-request-005-cache' );

@mkdir( $cacheDir );

/* The prime run uses the shared policy, so it stores an instrumented copy in
 * the opcache file cache. The debug run must reuse that copy and still bind
 * the breakpoint; it must not disable opcache and recompile the file. */
$null = substr( PHP_OS, 0, 3 ) == 'WIN' ? 'NUL' : '/dev/null';
$opcacheOptions = '-d opcache.enable=1 -d opcache.enable_cli=1 -d opcache.file_cache=' . escapeshellarg( $cacheDir );
$primeCommand = getenv( 'TEST_PHP_EXECUTABLE' ) . ' ' . getenv( 'TEST_PHP_ARGS' ) . ' ' . $opcacheOptions
	. ' -d xdebug.mode=debug -d xdebug.start_with_request=no -d xdebug.on_demand_debugging_enabled=0 -d xdebug.opcache_policy=shared '
	. escapeshellarg( $filename ) . " > {$null} 2>&1";
exec( $primeCommand );

$cached = new RecursiveIteratorIterator( new RecursiveDirectoryIterator( $cacheDir, FilesystemIterator::SKIP_DOTS ) );
echo 'cached by the instrumented run: ', iterator_count( $cached ) > 0 ? "yes" : "no", "\n\n";

$commands = array(
	"breakpoint_set -t line -f file://{$filename} -n 4",
	'run',
	'property_get -n $i',
	// ini_get("opcache.enable") . ":" . (int) opcache_get_status(false)["opcache_enabled"]
	'eval -- aW5pX2dldCgib3BjYWNoZS5lbmFibGUiKSAuICI6IiAuIChpbnQpIG9wY2FjaGVfZ2V0X3N0YXR1cyhmYWxzZSlbIm9wY2FjaGVfZW5hYmxlZCJd',
	'detach',
);

dbgpRunFile( $filename, $commands, array(
	'opcache.enable' => 1,
	'opcache.enable_cli' => 1,
	'opcache.file_cache' => $cacheDir,
	'xdebug.on_demand_debugging_enabled' => 0,
	'xdebug.opcache_policy' => 'shared',
) );

foreach ( new RecursiveIteratorIterator( new RecursiveDirectoryIterator( $cacheDir, FilesystemIterator::SKIP_DOTS ), RecursiveIteratorIterator::CHILD_FIRST ) as $entry )
{
	$entry->isDir() ? @rmdir( $entry->getPathname() ) : @unlink( $entry->getPathname() );
}
@rmdir( $cacheDir );
?>
--EXPECT--
cached by the instrumented run: yes

<?xml version="1.0" encoding="iso-8859-1"?>
<init xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" fileuri="file://opcache-shared-request-005.inc" language="PHP" xdebug:language_version="" protocol_version="1.0" appid=""><engine version=""><![CDATA[PHP Debugger]]></engine><author><![CDATA[Derick Rethans]]></author><url><![CDATA[https://xdebug.org]]></url><copyright><![CDATA[Copyright (c) 2002-2099 by Derick Rethans]]></copyright></init>

-> breakpoint_set -i 1 -t line -f file://opcache-shared-request-005.inc -n 4
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="breakpoint_set" transaction_id="1" id="{{PID}}0001"></response>

-> run -i 2
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="run" transaction_id="2" status="break" reason="ok"><xdebug:message filename="file://opcache-shared-request-005.inc" lineno="4"></xdebug:message></response>

-> property_get -i 3 -n $i
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="property_get" transaction_id="3"><property name="$i" fullname="$i" type="int"><![CDATA[0]]></property></response>

-> eval -i 4 -- aW5pX2dldCgib3BjYWNoZS5lbmFibGUiKSAuICI6IiAuIChpbnQpIG9wY2FjaGVfZ2V0X3N0YXR1cyhmYWxzZSlbIm9wY2FjaGVfZW5hYmxlZCJd
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="eval" transaction_id="4"><property type="string" size="3" encoding="base64"><![CDATA[MTox]]></property></response>

-> detach -i 5
<?xml version="1.0" encoding="iso-8859-1"?>
<response xmlns="urn:debugger_protocol_v1" xmlns:xdebug="https://xdebug.org/dbgp/xdebug" command="detach" transaction_id="5" status="stopping" reason="ok"></response>
