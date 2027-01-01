<?php
function workload(int $iter): string {
    $a = $iter * 2;
    $b = $a + 1;
    $c = "iter={$iter} a={$a} b={$b}";
    if (isset($_GET['warn'])) {
        trigger_error('test warning', E_USER_WARNING);
    }
    return $c;
}
