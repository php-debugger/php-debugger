<?php
register_shutdown_function(function () {
	echo "shutdown function ran\n";
});

$a = 1;
echo "after the break\n";
