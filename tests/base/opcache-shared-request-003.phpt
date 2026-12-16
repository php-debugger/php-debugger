--TEST--
xdebug_info() reports the shared policy and no bypass
--EXTENSIONS--
opcache
--INI--
opcache.enable=1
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

var_dump( str_contains( $info, 'OPcache is bypassed' ) );
foreach ( explode( "\n", $info ) as $line )
{
	if ( str_starts_with( $line, 'OPcache Policy' ) )
	{
		echo $line, "\n";
	}
}
?>
--EXPECT--
bool(false)
OPcache Policy => Shared (OPcache stays on and reuses one copy compiled for debugging)
