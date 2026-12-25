--TEST--
Scope: exit() in an exception handler ends the script with its status, as in a coroutine
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/*
 * The exception counts as handled. The other coroutines are cancelled and their finally blocks run, the finally()
 * handlers of the scope too, then the shutdown functions. No other handler is called.
 */
use Async\AsyncCancellation;
use Async\Future;
use Async\Scope;
use Async\TaskGroup;
use function Async\delay;
use function Async\spawn;
use function Async\suspend;
use function Async\timeout;

$exits = static function (Scope $scope, Async\Coroutine $coroutine, Throwable $e): void {
    echo 'handler: ', $e->getMessage(), "\n";
    exit(3);
};
$notCalled = static function (...$arguments): void {
    echo 'another handler: ', get_debug_type(end($arguments)), "\n";
};
$fails = static fn() => throw new RuntimeException('failure');

$scripts = [
    'the model: exit() in a coroutine' => static function (Scope $scope): void {
        $scope->spawn(static function (): void {
            echo "coroutine\n";
            exit(3);
        });
    },
    'handler of the scope' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        $scope->spawn($fails);
    },
    'exit() with a message' => static function (Scope $scope) use ($fails): void {
        $scope->setExceptionHandler(static fn() => exit("handler\n"));
        $scope->spawn($fails);
    },
    'the coroutine is held' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        $GLOBALS['held'] = $scope->spawn($fails);
    },
    'the handler waits first' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler(static function (...$arguments) use ($exits): void {
            delay(1);
            $exits(...$arguments);
        });
        $scope->spawn($fails);
    },
    'handler for child scopes' => static function (Scope $scope) use ($exits, $fails, $notCalled): void {
        $scope->setChildScopeExceptionHandler($exits);
        $scope->setExceptionHandler($notCalled);
        $GLOBALS['child'] = Scope::inherit($scope);
        $GLOBALS['child']->spawn($fails);
    },
    'another handler above' => static function (Scope $scope) use ($exits, $fails, $notCalled): void {
        $scope->setExceptionHandler($notCalled);
        $scope->setChildScopeExceptionHandler($notCalled);
        $GLOBALS['child'] = Scope::inherit($scope);
        $GLOBALS['child']->setExceptionHandler($exits);
        $GLOBALS['child']->spawn($fails);
    },
    'failure of a TaskGroup' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler(static fn($scope, $coroutine, $e) => $exits($scope, $coroutine, $e->getExceptions()[0]));
        $group = new TaskGroup(scope: $scope);
        $group->spawn($fails);
        suspend();
    },
    'failure of a Future' => static function (Scope $scope) use ($exits, $notCalled): void {
        set_exception_handler($notCalled);
        $scope->setExceptionHandler($exits);
        $scope->spawn(static fn() => Future::failed(new RuntimeException('failure')));
    },
    'failure of a finally() handler' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        $scope->finally(static function () use ($fails): void {
            delay(1);
            $fails();
        });
        $scope->dispose();
    },
    'finally() of the scope waits' => static function (Scope $scope) use ($exits, $fails): void {
        /* The scope goes with the coroutine that fails: its object goes before that. */
        $scope->allowZombies()->setExceptionHandler($exits);
        $scope->finally(static function (): void {
            delay(1);
            echo "finally() of the scope\n";
        });
        $scope->spawn(static function () use ($fails): void {
            while (isset($GLOBALS['scope'])) {
                suspend();
            }

            $fails();
        });
        suspend();
        unset($GLOBALS['scope']);
    },
    'somebody waits for the scope' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        $scope->spawn($fails);

        try {
            $scope->awaitCompletion(timeout(60000));
        } finally {
            echo "finally of the waiter\n";
        }
    },
    'during a shutdown' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        $scope->spawn(static function () use ($fails): void {
            try {
                delay(60000);
            } finally {
                $fails();
            }
        });
        suspend();
        exit(4);
    },
    'an exception has begun the shutdown' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        $scope->spawn(static function () use ($fails): void {
            try {
                delay(60000);
            } finally {
                $fails();
            }
        });
        suspend();
        throw new LogicException('first');
    },
    'in a coroutine of a shutdown function' => static function (Scope $scope) use ($exits, $fails): void {
        $scope->setExceptionHandler($exits);
        register_shutdown_function(static fn() => $scope->spawn($fails));
        exit(4);
    },
];

if (isset($argv[1])) {
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });
    $started = false;
    spawn(static function () use (&$started): void {
        $started = true;

        try {
            delay(60000);
        } finally {
            echo "other coroutine: finally\n";
        }
    });

    while (!$started) {
        suspend();
    }

    $scope = new Scope();
    $scripts[$argv[1]]($scope);

    try {
        delay(10000);
        echo "must not go on\n";
        exit(100);
    } catch (AsyncCancellation) {
        return;
    }
}

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, $name];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $output = stream_get_contents($pipes[1]);
    echo preg_replace(['/ in .*/', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', $output);
    echo 'status ', proc_close($process), "\n";
}
?>
--EXPECT--
-- the model: exit() in a coroutine
coroutine
other coroutine: finally
shutdown function
status 3
-- handler of the scope
handler: failure
other coroutine: finally
shutdown function
status 3
-- exit() with a message
handler
other coroutine: finally
shutdown function
status 0
-- the coroutine is held
handler: failure
other coroutine: finally
shutdown function
status 3
-- the handler waits first
handler: failure
other coroutine: finally
shutdown function
status 3
-- handler for child scopes
handler: failure
other coroutine: finally
shutdown function
status 3
-- another handler above
handler: failure
other coroutine: finally
shutdown function
status 3
-- failure of a TaskGroup
handler: failure
other coroutine: finally
shutdown function
status 3
-- failure of a Future
handler: failure
other coroutine: finally
shutdown function
status 3
-- failure of a finally() handler
handler: failure
other coroutine: finally
shutdown function
status 3
-- finally() of the scope waits
handler: failure
other coroutine: finally
finally() of the scope
shutdown function
status 3
-- somebody waits for the scope
handler: failure
finally of the waiter
other coroutine: finally
shutdown function
status 3
-- during a shutdown
other coroutine: finally
handler: failure
shutdown function
status 3
-- an exception has begun the shutdown
other coroutine: finally
handler: failure
Fatal error: Uncaught LogicException: first
shutdown function
status 255
-- in a coroutine of a shutdown function
other coroutine: finally
shutdown function
handler: failure
status 3
