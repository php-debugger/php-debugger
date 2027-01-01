<?php
// Minimal FrankenPHP worker. Each iteration of the loop is a separate HTTP
// request handled by the SAME long-lived PHP process — the exact path we
// need the SAPI activate/deactivate hooks for.
ignore_user_abort(true);

// Throw on warnings, as the error handlers of Laravel and Symfony do. Only for
// E_WARNING, so that the E_USER_WARNING in lib.php reaches the debugger.
set_error_handler(static function (int $type, string $message, string $file, int $line): never {
    throw new ErrorException($message, 0, $type, $file, $line);
}, E_WARNING);

$counter = 0;
$handler = static function () use (&$counter) {
    $counter++;
    if (isset($_GET['connect'])) {
        // No statement of this request may run after the call
        return xdebug_connect_to_client();
    }
    require __DIR__ . '/index.php';
};

while (frankenphp_handle_request($handler)) {
    gc_collect_cycles();
}
