<?php
class Item
{
	public function __construct(public int $id)
	{
	}

	public function __destruct()
	{
		$inDestruct = $this->id;
	}
}

class OtherItem extends Item
{
}

function cb($value)
{
	$double = $value * 2;
	return $double;
}

function items()
{
	$first = new Item(1);
	$second = new OtherItem(2);
	$third = new Item(3);
}

function work()
{
	xdebug_break();
	$mapped = array_map('cb', [1, 2, 3]);
	$short = array_map(fn($value) => $value + 1, [1, 2]);
	items();
	return $mapped;
}

cb(0);
items();
$result = work();
$done = true;
