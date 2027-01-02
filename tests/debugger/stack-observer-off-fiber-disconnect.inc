<?php
function work()
{
	xdebug_break();
	return 1;
}

function later($value)
{
	return $value + 1;
}

function starter()
{
	return later((new Fiber('work'))->start());
}

starter();
later(1);
echo "ran";
