<?php
function spawn($x) {
	$pid = pcntl_fork();
	if ($pid === 0) {
		$c = $x + 1;
		exit(0);
	}
	return $pid;
}
$p = spawn(41);
