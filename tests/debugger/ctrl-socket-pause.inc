<?php
$i = 0;
while ($i < 3) {
	if ($i === 0) {
		// Signal and wait in one statement so no poll can occur between them.
		fwrite(STDOUT, "ready\n") && fgets(STDIN);
	}
	$i++;
	$j = $i * 2;
}
