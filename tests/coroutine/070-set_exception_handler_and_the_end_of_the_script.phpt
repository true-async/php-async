--TEST--
set_exception_handler() is not called for an exit() of a coroutine, and gets an uncaught exception of a coroutine itself, once
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* The shutdown cancels the main coroutine. That cancellation leaves the script like an uncaught exception and is no failure.
 * The handler is called when every coroutine has ended. Its own exit() then sets the status and its own exception is fatal,
 * as without coroutines. */
use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\graceful_shutdown;
use function Async\spawn;
use function Async\suspend;

$fails = static fn() => throw new RuntimeException('failure');

$scripts = [
    'exit()' => static function (): void {
        spawn(static fn() => exit(3));
        delay(3600000);
    },
    'exit(), and the handler would exit too' => static function (): void {
        $GLOBALS['then'] = static fn() => exit(1);
        spawn(static fn() => exit(3));
        delay(3600000);
    },
    'graceful_shutdown()' => static function (): void {
        spawn(graceful_shutdown(...));
        delay(3600000);
    },
    'uncaught exception' => static function () use ($fails): void {
        spawn($fails);
        delay(3600000);
    },
    'uncaught exception, the script has ended' => static function () use ($fails): void {
        spawn($fails);
    },
    'uncaught exception, and the handler exits' => static function () use ($fails): void {
        $GLOBALS['then'] = static fn() => exit(4);
        spawn($fails);
        delay(3600000);
    },
    'uncaught exception, and the handler throws' => static function () use ($fails): void {
        $GLOBALS['then'] = static fn() => throw new LogicException('handler');
        spawn($fails);
        delay(3600000);
    },
    'uncaught exception, and the handler waits' => static function () use ($fails): void {
        $GLOBALS['then'] = static function (): void {
            delay(1);
            echo "handler has waited\n";
        };
        spawn($fails);
        delay(3600000);
    },
    'uncaught exception, and what the handler starts fails' => static function () use ($fails): void {
        $GLOBALS['then'] = static fn() => spawn(static fn() => throw new LogicException('started by the handler'));
        spawn($fails);
        delay(3600000);
    },
    'failure of a Future, and the handler exits' => static function (): void {
        $GLOBALS['then'] = static fn() => exit(4);
        Future::failed(new RuntimeException('failure'));
        delay(3600000);
    },
    'uncaught exception of a handler of the scope' => static function () use ($fails): void {
        $GLOBALS['scope'] = new Scope();
        $GLOBALS['scope']->setExceptionHandler(static fn() => throw new LogicException('of the handler'));
        $GLOBALS['scope']->spawn($fails);
        delay(3600000);
    },
    'failure of a Future, and a handler of the scope throws' => static function (): void {
        $GLOBALS['scope'] = new Scope();
        $GLOBALS['scope']->setExceptionHandler(static fn() => throw new LogicException('of the handler'));
        $GLOBALS['scope']->spawn(static fn() => Future::failed(new RuntimeException('failure')));
        delay(3600000);
    },
    'the script throws while it is cancelled' => static function () use ($fails): void {
        spawn(static fn() => exit(3));

        try {
            delay(3600000);
        } finally {
            $fails();
        }
    },
    'another coroutine throws while it is cancelled' => static function () use ($fails): void {
        $started = false;
        spawn(static function () use ($fails, &$started): void {
            $started = true;

            try {
                delay(3600000);
            } finally {
                $fails();
            }
        });

        while (!$started) {
            suspend();
        }

        exit(3);
    },
    'the script ends by a cancellation that is not its own' => static function (): void {
        $coroutine = spawn(static fn() => delay(3600000));
        $coroutine->cancel(new AsyncCancellation('of another coroutine'));
        await($coroutine);
    },
    'nothing can go on' => static function (): void {
        await(new Future(new FutureState()));
    },
];

if (isset($argv[1])) {
    $then = null;
    set_exception_handler(static function (Throwable $e): void {
        for ($chain = []; $e !== null; $e = $e->getPrevious()) {
            $chain[] = get_class($e) . ' ' . $e->getMessage();
        }

        echo 'handler: ', implode(' <- ', $chain), "\n";

        if ($GLOBALS['then'] !== null) {
            $GLOBALS['then']();
        }
    });
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });

    if ($argv[1] !== 'nothing can go on') {
        $started = false;
        spawn(static function () use (&$started): void {
            $started = true;

            try {
                delay($GLOBALS['argv'][1] === 'the script ends by a cancellation that is not its own' ? 1 : 3600000);
            } finally {
                suspend();
                echo "other coroutine: finally\n";
            }
        });

        while (!$started) {
            suspend();
        }
    }

    $scripts[$argv[1]]();

    return;
}

$run = static function (array $arguments): void {
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0',
        '-d', 'async.debug_deadlock=0', ...$arguments];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    echo preg_replace(['/ in (?!waiting).*/', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', stream_get_contents($pipes[1]));
    echo 'status ', proc_close($process), "\n";
};

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $run([__FILE__, $name]);
}

/* The code of the command line does not go through the execution of a file. */
echo "-- php -r\n";
$code = 'register_shutdown_function(fn() => print("shutdown function\n")); Async\spawn(fn() => exit(3)); Async\delay(3600000);';
$run(['-r', $code]);

/* The script itself is not executed then. */
echo "-- auto_prepend_file\n";
$prepended = __DIR__ . '/070-set_exception_handler_and_the_end_of_the_script.prepend.php';
file_put_contents($prepended, "<?php $code");
$run(['-d', "auto_prepend_file=$prepended", __FILE__, 'nothing can go on']);
?>
--CLEAN--
<?php
@unlink(__DIR__ . '/070-set_exception_handler_and_the_end_of_the_script.prepend.php');
?>
--EXPECT--
-- exit()
other coroutine: finally
shutdown function
status 3
-- exit(), and the handler would exit too
other coroutine: finally
shutdown function
status 3
-- graceful_shutdown()
other coroutine: finally
shutdown function
status 0
-- uncaught exception
other coroutine: finally
handler: RuntimeException failure
shutdown function
status 0
-- uncaught exception, the script has ended
other coroutine: finally
handler: RuntimeException failure
shutdown function
status 0
-- uncaught exception, and the handler exits
other coroutine: finally
handler: RuntimeException failure
shutdown function
status 4
-- uncaught exception, and the handler throws
other coroutine: finally
handler: RuntimeException failure
Fatal error: Uncaught LogicException: handler
shutdown function
status 255
-- uncaught exception, and the handler waits
other coroutine: finally
handler: RuntimeException failure
handler has waited
shutdown function
status 0
-- uncaught exception, and what the handler starts fails
other coroutine: finally
handler: RuntimeException failure
Fatal error: Uncaught LogicException: started by the handler
shutdown function
status 255
-- failure of a Future, and the handler exits
other coroutine: finally
handler: RuntimeException failure
shutdown function
status 4
-- uncaught exception of a handler of the scope
other coroutine: finally
handler: LogicException of the handler <- RuntimeException failure
shutdown function
status 0
-- failure of a Future, and a handler of the scope throws
other coroutine: finally
handler: LogicException of the handler <- RuntimeException failure
shutdown function
status 0
-- the script throws while it is cancelled
handler: RuntimeException failure <- Async\AsyncCancellation Graceful shutdown
other coroutine: finally
shutdown function
status 3
-- another coroutine throws while it is cancelled
other coroutine: finally
handler: RuntimeException failure <- Async\AsyncCancellation Graceful shutdown
shutdown function
status 3
-- the script ends by a cancellation that is not its own
handler: Async\AsyncCancellation of another coroutine
other coroutine: finally
shutdown function
status 0
-- nothing can go on
handler: Async\DeadlockError Deadlock detected: no active coroutines, 1 coroutines in waiting
shutdown function
status 0
-- php -r
shutdown function
status 3
-- auto_prepend_file
shutdown function
status 3
