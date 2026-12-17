--TEST--
xdebug_info() reports bypass as the policy in effect when shared is configured but OPcache is disabled
--EXTENSIONS--
opcache
--INI--
opcache.enable=0
opcache.enable_cli=1
xdebug.mode=debug
xdebug.start_with_request=no
xdebug.opcache_policy=shared
xdebug.on_demand_debugging_enabled=1
--FILE--
<?php
ob_start();
xdebug_info();
$info = ob_get_clean();

foreach ( explode( "\n", $info ) as $line )
{
	if ( str_starts_with( $line, 'OPcache Policy' ) )
	{
		echo $line, "\n";
	}
}
?>
--EXPECT--
OPcache Policy => Bypass (xdebug.opcache_policy=shared, but OPcache is not enabled for this request)
