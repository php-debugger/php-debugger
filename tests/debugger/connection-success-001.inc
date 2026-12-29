<?php
$connected = xdebug_connect_to_client();
$active = xdebug_is_debugger_active();
echo $connected ? "connected\n" : "not connected\n";
