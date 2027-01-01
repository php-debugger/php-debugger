<?php
function helper($value)
{
	$double = $value * 2;
	return $double;
}

function work()
{
	$inWork = helper(1);
	xdebug_break();
	$inWork++;
	return helper($inWork) + helper(
		$inWork
	);
}

$result = helper(5);
$result = work();
$after = helper($result);
$done = true;
