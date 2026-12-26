--TEST--
Scope: an exception handler that waits is told to end with the script, and terminated after async.shutdown_grace
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* It runs in a coroutine that counts as finished already: what ends the script has to find it there, be it an exit(), a
 * fatal error or a deadlock. A read from a socket suspends it, as any code. */
use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\graceful_shutdown;
use function Async\spawn;
use function Async\suspend;

$waits = static function (): void {
    echo "handler\n";
    $GLOBALS['waiting'] = true;

    try {
        delay(3600000);
    } finally {
        echo "handler: finally\n";
    }
};
$fails = static fn() => throw new RuntimeException('failure');
$start = static function (Scope $scope, Closure $handler) use ($fails): void {
    $scope->setExceptionHandler($handler);
    $scope->spawn($fails);

    while (!$GLOBALS['waiting']) {
        suspend();
    }
};

$scripts = [
    'exit() of the script' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope, $waits);
        exit(3);
    },
    'exit() of a coroutine' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope, $waits);
        spawn(static fn() => exit(3));
        delay(3600000);
    },
    'handler for child scopes' => static function (Scope $scope) use ($fails, $waits): void {
        $scope->setChildScopeExceptionHandler($waits);
        $child = Scope::inherit($scope);
        $child->spawn($fails);

        while (!$GLOBALS['waiting']) {
            suspend();
        }

        exit(3);
    },
    'failure of a Future' => static function (Scope $scope) use ($waits): void {
        $scope->setExceptionHandler($waits);
        $scope->spawn(static fn() => Future::failed(new RuntimeException('failure')));

        while (!$GLOBALS['waiting']) {
            suspend();
        }

        exit(3);
    },
    'failure of a finally() handler' => static function (Scope $scope) use ($fails, $waits): void {
        $scope->setExceptionHandler($waits);
        $scope->finally($fails);
        $scope->dispose();

        while (!$GLOBALS['waiting']) {
            suspend();
        }

        exit(3);
    },
    'graceful_shutdown()' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope, $waits);
        graceful_shutdown();
    },
    'uncaught exception elsewhere' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope, $waits);
        spawn(static fn() => throw new LogicException('another'));
        delay(3600000);
    },
    'it exits itself then' => static function (Scope $scope) use ($start): void {
        $start($scope, static function (): void {
            $GLOBALS['waiting'] = true;

            try {
                delay(3600000);
            } finally {
                exit(5);
            }
        });
        exit(3);
    },
    'it catches every cancellation' => static function (Scope $scope) use ($start): void {
        $start($scope, static function (): void {
            $GLOBALS['waiting'] = true;

            while (true) {
                try {
                    delay(3600000);
                } catch (AsyncCancellation) {
                    echo "handler: cancelled\n";
                }
            }
        });
        exit(3);
    },
    'it is called during the shutdown' => static function (Scope $scope) use ($waits): void {
        $scope->setExceptionHandler($waits);
        $scope->spawn(static function (): void {
            $GLOBALS['waiting'] = true;

            try {
                delay(3600000);
            } finally {
                throw new RuntimeException('failure');
            }
        });

        while (!$GLOBALS['waiting']) {
            suspend();
        }

        exit(3);
    },
    'nothing can wake it' => static function (Scope $scope) use ($start): void {
        $start($scope, static function (): void {
            echo "handler\n";
            $GLOBALS['waiting'] = true;

            try {
                (new Future(new FutureState()))->await();
            } finally {
                echo "handler: finally\n";
            }
        });
    },
    'fatal error of the script' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope, $waits);
        eval('interface A {} class B extends A {}');
    },
    'fatal error of a coroutine' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope, $waits);
        spawn(static fn() => eval('interface A {} class B extends A {}'));
        delay(3600000);
    },
    /* The handler reports a failure. That is not what the scope is cancelled for. */
    'only the scope is cancelled' => static function (Scope $scope) use ($start): void {
        $cancelled = false;
        $start($scope, static function () use (&$cancelled): void {
            $GLOBALS['waiting'] = true;

            while (!$cancelled) {
                delay(1);
            }

            echo "handler goes on\n";
        });
        $scope->cancel();
        $cancelled = true;
        $scope->awaitAfterCancellation();
        echo "the scope is empty\n";
    },
    /* The scope lets its coroutines go on. They do not keep the process alone, and a handler that runs in one neither. */
    'the scope is disposed safely, and the script ends' => static function (Scope $scope) use ($start, $waits): void {
        $start($scope->allowZombies(), $waits);
        $scope->disposeSafely();
        $scope->disposeSafely();
    },
    'the scope is disposed safely, and somebody waits for it' => static function (Scope $scope) use ($start): void {
        $gate = new FutureState();
        $start($scope->allowZombies(), static function () use ($gate): void {
            $GLOBALS['waiting'] = true;
            (new Future($gate))->await();
            echo "handler goes on\n";
        });
        $scope->disposeSafely();
        $ended = false;
        $waiter = spawn(static function () use ($scope, &$ended): void {
            $GLOBALS['waiter'] = true;
            $scope->awaitAfterCancellation();
            $ended = true;
        });

        while (!isset($GLOBALS['waiter'])) {
            suspend();
        }

        for ($i = 0; $i < 10; $i++) {
            suspend();
        }

        echo $ended ? "the waiter was told too early\n" : "the handler still waits\n";
        $gate->complete(null);
        await($waiter);
        echo "the scope is empty\n";
    },
    'the same, and it catches every cancellation' => static function (Scope $scope) use ($start): void {
        $start($scope->allowZombies(), static function (): void {
            $GLOBALS['waiting'] = true;

            while (true) {
                try {
                    delay(3600000);
                } catch (AsyncCancellation) {
                    echo "handler: cancelled\n";
                }
            }
        });
        $scope->disposeSafely();
    },
    'it waits for a socket' => static function (Scope $scope) use ($start): void {
        $server = stream_socket_server('tcp://127.0.0.1:0');
        $start($scope, static function () use ($server): void {
            $client = stream_socket_client('tcp://' . stream_socket_get_name($server, false));
            $GLOBALS['waiting'] = true;
            echo 'handler: ', fgets($client);
        });
        fwrite(stream_socket_accept($server), "written by another coroutine\n");
    },
];

if (isset($argv[1])) {
    $waiting = false;
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });
    $scope = new Scope();
    $scripts[$argv[1]]($scope);

    return;
}

/* These wait for the end of the grace. */
$short = ['it catches every cancellation', 'it is called during the shutdown', 'the same, and it catches every cancellation'];

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', '-d', 'async.debug_deadlock=0',
        '-d', 'async.shutdown_grace=' . (in_array($name, $short, true) ? 100 : 3600000), __FILE__, $name];
    $file = __DIR__ . '/108-exception_handler_that_waits_for_ever.out.txt';
    $process = proc_open($command, [1 => ['file', $file, 'w'], 2 => ['redirect', 1]], $pipes);
    /* Only a script that hangs is stopped so. */
    $end = hrtime(true) + 30_000_000_000;

    while (($status = proc_get_status($process))['running'] && hrtime(true) < $end) {
        delay(5);
    }

    if ($status['running']) {
        proc_terminate($process, 9);
        proc_close($process);
        echo substr(file_get_contents($file), 0, 300), "\nTHE PROCESS DOES NOT END\n";
        continue;
    }

    proc_close($process);
    echo preg_replace(['/ in (?!waiting).*/', '/^(Stack trace:|#\d.*|  thrown)\n/m', '/^\R/m'], '', file_get_contents($file));
    echo "status {$status['exitcode']}\n";
}
?>
--CLEAN--
<?php
@unlink(__DIR__ . '/108-exception_handler_that_waits_for_ever.out.txt');
?>
--EXPECT--
-- exit() of the script
handler
handler: finally
shutdown function
status 3
-- exit() of a coroutine
handler
handler: finally
shutdown function
status 3
-- handler for child scopes
handler
handler: finally
shutdown function
status 3
-- failure of a Future
handler
handler: finally
shutdown function
status 3
-- failure of a finally() handler
handler
handler: finally
shutdown function
status 3
-- graceful_shutdown()
handler
handler: finally
shutdown function
status 0
-- uncaught exception elsewhere
handler
handler: finally
Fatal error: Uncaught LogicException: another
shutdown function
status 255
-- it exits itself then
shutdown function
status 5
-- it catches every cancellation
handler: cancelled
Warning: 1 coroutine(s) did not end within async.shutdown_grace after the shutdown cancellation and are terminated
shutdown function
status 3
-- it is called during the shutdown
handler
handler: finally
shutdown function
status 3
-- nothing can wake it
handler
handler: finally
Fatal error: Uncaught Async\DeadlockError: Deadlock detected: no active coroutines, 1 coroutines in waiting
shutdown function
status 255
-- fatal error of the script
handler
Fatal error: Class B cannot extend interface A
shutdown function
status 255
-- fatal error of a coroutine
handler
Fatal error: Class B cannot extend interface A
shutdown function
status 255
-- only the scope is cancelled
handler goes on
the scope is empty
shutdown function
status 0
-- the scope is disposed safely, and the script ends
handler
handler: finally
shutdown function
status 0
-- the scope is disposed safely, and somebody waits for it
the handler still waits
handler goes on
the scope is empty
shutdown function
status 0
-- the same, and it catches every cancellation
handler: cancelled
Warning: 1 zombie coroutine(s) did not end within async.shutdown_grace after the final cancellation and are terminated
shutdown function
status 0
-- it waits for a socket
handler: written by another coroutine
shutdown function
status 0
