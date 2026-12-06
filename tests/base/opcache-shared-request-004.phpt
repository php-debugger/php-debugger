--TEST--
On-demand debugging with the shared policy reports that opcache stays enabled
--EXTENSIONS--
opcache
--INI--
opcache.enable=1
opcache.enable_cli=1
xdebug.mode=debug
xdebug.start_with_request=no
xdebug.opcache_policy=shared
xdebug.on_demand_debugging_enabled=1
xdebug.log={TMPFILE:opcache-shared-request-004.txt}
xdebug.log_level=7
--FILE--
<?php
require __DIR__ . '/../utils.inc';

$logFileName = getTmpFile( 'opcache-shared-request-004.txt' );
echo file_get_contents( $logFileName );
@unlink( $logFileName );
?>
--EXPECTF--
%A[Config] INFO: Every request is compiled with debugging instrumentation because xdebug.on_demand_debugging_enabled=1 needs the statement handler. OPcache stays enabled and the instrumented variant is shared; set it to 0 to restore the idle fast path.%A
