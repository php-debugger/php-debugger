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
%A[Config] INFO: Every request is compiled with debugging instrumentation because xdebug.on_demand_debugging_enabled=1 needs the statement handler. OPcache stays enabled and reuses one copy compiled with debugging support; set it to 0 so requests without a debugger keep the normal OPcache speed.%A
