<?php
function work()
{
	return "ran";
}

echo work(), "\n";
try {
	throw new Exception("after detach");
} catch (Exception $e) {
	echo $e->getMessage(), "\n";
}
