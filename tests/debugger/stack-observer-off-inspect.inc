<?php
class Info extends ArrayObject
{
	public function __debugInfo(): array
	{
		$inDebugInfo = ['size' => 3];
		return $inDebugInfo;
	}
}

function work(Info $info)
{
	$inWork = 1;
	echo $undefined;
	$inWork++;
	return $info;
}

$info = new Info;
ob_start();
var_dump($info);
ob_end_clean();
xdebug_break();
$result = work($info);
$done = true;
