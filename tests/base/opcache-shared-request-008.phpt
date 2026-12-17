--TEST--
Shared policy falls back to bypass when opcache.enable=0
--EXTENSIONS--
opcache
--INI--
opcache.enable=0
opcache.enable_cli=1
xdebug.mode=debug
xdebug.start_with_request=no
xdebug.opcache_policy=shared
xdebug.on_demand_debugging_enabled=1
xdebug.log={TMPFILE:opcache-shared-request-008.txt}
xdebug.log_level=7
--FILE--
<?php
require __DIR__ . '/../utils.inc';

$logFileName = getTmpFile( 'opcache-shared-request-008.txt' );
echo file_get_contents( $logFileName );
@unlink( $logFileName );
?>
--EXPECTF--
%A[Config] INFO: OPcache is bypassed for every request because xdebug.on_demand_debugging_enabled=1 needs each request compiled with debugging instrumentation.%A
