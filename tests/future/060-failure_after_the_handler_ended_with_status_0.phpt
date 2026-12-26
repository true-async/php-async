--TEST--
Future: a failure that nobody has taken is no mere warning when the script would end with status 0
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* After an uncaught exception or a fatal error the first one stays the error of the script, and what follows is printed as a
 * warning. With status 0 there is no error that stays. */
use Async\Future;

if (isset($argv[1])) {
    set_exception_handler(static function (Throwable $e) use ($argv): void {
        echo 'handler: ', $e->getMessage(), "\n";
        exit((int) $argv[1]);
    });
    $future = Future::failed(new RuntimeException('of the future'));
    throw new LogicException('uncaught');
}

foreach ([0, 4] as $status) {
    echo "-- exit($status) in set_exception_handler()\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, (string) $status];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $output = stream_get_contents($pipes[1]);
    echo preg_replace(['/ in .*/', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', $output);
    echo 'status ', proc_close($process), "\n";
}
?>
--EXPECT--
-- exit(0) in set_exception_handler()
handler: uncaught
Fatal error: Uncaught RuntimeException: of the future
status 255
-- exit(4) in set_exception_handler()
handler: uncaught
Warning: Uncaught RuntimeException: of the future
status 4
