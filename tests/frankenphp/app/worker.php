<?php
// Minimal FrankenPHP worker. Each iteration of the loop is a separate HTTP
// request handled by the SAME long-lived PHP process — the exact path we
// need the SAPI activate/deactivate hooks for.
ignore_user_abort(true);

// Throw on warnings, as the error handlers of Laravel and Symfony do. Only for
// E_WARNING, so that the E_USER_WARNING in lib.php reaches the debugger. The one
// about too many request variables goes on to PHP's own handler: it is raised
// before the request has started, where FrankenPHP before 1.14 calls this one.
set_error_handler(static function (int $type, string $message, string $file, int $line): bool {
    if (str_contains($message, 'Input variables exceeded')) {
        return false;
    }
    throw new ErrorException($message, 0, $type, $file, $line);
}, E_WARNING);

// Code that runs between two requests, such as a framework's cleanup
function after_request(): void {
    trigger_error('warning between requests', E_USER_WARNING);
}

$counter = 0;
$warn_after = false;
$handler = static function () use (&$counter, &$warn_after) {
    $counter++;
    $warn_after = isset($_GET['warn_after']);
    if (isset($_GET['connect'])) {
        // No statement of this request may run after the call
        return xdebug_connect_to_client();
    }
    require __DIR__ . '/index.php';
};

while (frankenphp_handle_request($handler)) {
    gc_collect_cycles();
    if ($warn_after) {
        after_request();
    }
}
