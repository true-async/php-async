--TEST--
exit() in a coroutine sets the status while a shutdown function, a destructor or an output callback waits
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* The engine calls these after the script, with no code around them. The cancellation that ends the main coroutine there is
 * no uncaught exception: nobody is told, and the next shutdown function runs. */
use Async\AsyncCancellation;
use function Async\await;
use function Async\delay;
use function Async\spawn;

$waits = static function (): void {
    spawn(static fn() => exit(5));
    delay(3600000);
    echo "must not go on\n";
};

final class Waits
{
    public function __construct(private Closure $waits) {}

    public function __destruct()
    {
        ($this->waits)();
    }
}

$scripts = [
    'shutdown function' => static function () use ($waits): void {
        register_shutdown_function($waits);
    },
    'destructor' => static function () use ($waits): void {
        $GLOBALS['object'] = new Waits($waits);
    },
    'output callback' => static function () use ($waits): void {
        $called = false;
        ob_start(static function (string $buffer) use ($waits, &$called): string {
            if (!$called) {
                $called = true;
                $waits();
            }

            return $buffer;
        });
    },
    /* This one is not told to end: it is a failure like any other. */
    'cancellation of another coroutine' => static function (): void {
        register_shutdown_function(static function (): void {
            $coroutine = spawn(static fn() => delay(3600000));
            $coroutine->cancel(new AsyncCancellation('of another coroutine'));
            await($coroutine);
        });
    },
    'exception while it is cancelled' => static function (): void {
        register_shutdown_function(static function (): void {
            spawn(static fn() => exit(5));

            try {
                delay(3600000);
            } finally {
                throw new RuntimeException('failure');
            }
        });
    },
];

if (isset($argv[1])) {
    if ($argv[2] === 'handler') {
        set_exception_handler(static function (Throwable $e): void {
            echo 'handler: ', get_class($e), ' ', $e->getMessage(), "\n";
        });
    }

    $scripts[$argv[1]]();
    register_shutdown_function(static function (): void {
        echo "next shutdown function\n";
    });

    return;
}

foreach (array_keys($scripts) as $name) {
    foreach (['no handler', 'handler'] as $handler) {
        echo "-- $name, $handler\n";
        $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, $name, $handler];
        $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
        $output = stream_get_contents($pipes[1]);
        echo preg_replace(['/ in .*/', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', $output);
        echo 'status ', proc_close($process), "\n";
    }
}
?>
--EXPECT--
-- shutdown function, no handler
next shutdown function
status 5
-- shutdown function, handler
next shutdown function
status 5
-- destructor, no handler
next shutdown function
status 5
-- destructor, handler
next shutdown function
status 5
-- output callback, no handler
next shutdown function
status 5
-- output callback, handler
next shutdown function
status 5
-- cancellation of another coroutine, no handler
Fatal error: Uncaught Async\AsyncCancellation: of another coroutine
status 255
-- cancellation of another coroutine, handler
handler: Async\AsyncCancellation of another coroutine
next shutdown function
status 0
-- exception while it is cancelled, no handler
Fatal error: Uncaught Async\AsyncCancellation: Graceful shutdown
Next RuntimeException: failure
status 255
-- exception while it is cancelled, handler
handler: RuntimeException failure
next shutdown function
status 5
