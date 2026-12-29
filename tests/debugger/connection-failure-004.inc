<?php
$port = ini_get('xdebug.client_port');

/* Nothing listens on this port, so this attempt fails */
ini_set('xdebug.client_port', '9119');
$connected = xdebug_connect_to_client();

/* The IDE is reachable again: xdebug_break() must make its own attempt */
ini_set('xdebug.client_port', $port);
$broke = xdebug_break();
echo $connected ? "connected\n" : "not connected\n";
