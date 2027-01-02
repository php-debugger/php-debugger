<?php
function leaf($value)
{
	return $value;
}

function calls($depth, $count)
{
	if ($depth > 1) {
		return calls($depth - 1, $count);
	}
	$start = hrtime(true);
	for ($i = 0; $i < $count; $i++) {
		$sum = leaf(1) + leaf(2);
		$sum = array_map('leaf', [1, 2]);
	}
	return hrtime(true) - $start;
}

calls(2, 1);
xdebug_break();
$shallow = min(calls(1, 5000), calls(1, 5000));
$deep = min(calls(5000, 5000), calls(5000, 5000));
$result = $deep < 5 * $shallow ? 'as fast' : 'slower';
$done = true;
