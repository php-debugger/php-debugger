<?php
function inner($value)
{
	$inInner = $value;
	return $inInner;
}

function work()
{
	$inWork = inner(1);
	xdebug_break();
	$inWork++;
	$received = Fiber::suspend($inWork);
	$inWork = inner($received);
	return $inWork;
}

function starter(Fiber $fiber)
{
	$inStarter = inner(2);
	$fiber->start();
	return $inStarter;
}

function other(Fiber $fiber)
{
	$inOther = inner(3);
	$fiber->resume($inOther);
	return $inOther;
}

$fiber = new Fiber('work');
$started = starter($fiber);
$resumed = other($fiber);
$done = true;
