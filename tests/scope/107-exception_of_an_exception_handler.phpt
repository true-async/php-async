--TEST--
Scope: an exception thrown by an exception handler goes on in place of the one it was called for
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* It has the first one as previous and goes to the next handler: of the scope itself after that for child scopes, of the
 * scopes above, set_exception_handler(), else it is fatal, also when the script holds the coroutine. The handler that threw
 * it is not called again. */
use Async\AsyncCancellation;
use Async\Future;
use Async\Scope;
use Async\TaskGroup;
use function Async\await;
use function Async\suspend;

$chain = static function (Throwable $e): string {
    for ($names = []; $e !== null; $e = $e->getPrevious()) {
        $names[] = $e->getMessage();
    }

    return implode(' <- ', $names);
};
$fails = static fn() => throw new RuntimeException('first');
$throws = static function (Scope $scope, $coroutine, Throwable $e) use ($chain): void {
    echo 'handler: ', $chain($e), "\n";
    throw new LogicException('second');
};
$takes = static fn(string $name) => static function (...$arguments) use ($name, $chain): array {
    echo "$name: ", $chain(end($arguments)), "\n";
    return ['a value nobody wants'];
};
$until = static function (Closure $condition): void {
    while (!$condition()) {
        suspend();
    }
};

$scripts = [
    'nobody holds the coroutine' => static function (Scope $scope) use ($throws, $fails): void {
        $scope->setExceptionHandler($throws);
        $scope->spawn($fails);
    },
    'the coroutine is held: an await() after it gives its own exception' => static function (
        Scope $scope,
    ) use ($throws, $fails, $until, $chain): void {
        $scope->setExceptionHandler($throws);
        $coroutine = $scope->spawn($fails);

        try {
            $until($coroutine->isCompleted(...));
            suspend();
            suspend();
            echo "must not go on\n";
        } catch (AsyncCancellation) {
            try {
                await($coroutine);
            } catch (Throwable $e) {
                echo 'await: ', $chain($e), "\n";
            }
        }
    },
    'the handler has chained them' => static function (Scope $scope) use ($fails): void {
        $scope->setExceptionHandler(static fn($scope, $coroutine, $e) => throw new LogicException('second', 0, $e));
        $scope->spawn($fails);
    },
    'the handler throws the same one' => static function (Scope $scope) use ($fails): void {
        $scope->setExceptionHandler(static function ($scope, $coroutine, $e): void {
            echo "handler\n";
            throw $e;
        });
        $scope->spawn($fails);
    },
    'the same one, and the coroutine is held: an await() may still take it' => static function (
        Scope $scope,
    ) use ($fails, $until, $chain): void {
        $scope->setExceptionHandler(static function ($scope, $coroutine, $e): void {
            echo "handler\n";
            throw $e;
        });
        $coroutine = $scope->spawn($fails);
        $until($coroutine->isCompleted(...));

        try {
            await($coroutine);
        } catch (Throwable $e) {
            echo 'await: ', $chain($e), "\n";
        }
    },
    'the handler of the parent takes it' => static function (Scope $scope) use ($throws, $fails, $takes): void {
        $scope->setExceptionHandler($takes('parent'));
        $GLOBALS['child'] = Scope::inherit($scope);
        $GLOBALS['child']->setExceptionHandler($throws);
        $GLOBALS['child']->spawn($fails);
    },
    'the handler of the parent throws too' => static function (Scope $scope) use ($throws, $fails, $chain): void {
        $scope->setExceptionHandler(static function ($scope, $coroutine, $e) use ($chain): void {
            echo 'parent: ', $chain($e), "\n";
            throw new DomainException('third');
        });
        $GLOBALS['child'] = Scope::inherit($scope);
        $GLOBALS['child']->setExceptionHandler($throws);
        $GLOBALS['child']->spawn($fails);
    },
    'handler for child scopes' => static function (Scope $scope) use ($throws, $fails): void {
        $scope->setChildScopeExceptionHandler($throws);
        $GLOBALS['child'] = Scope::inherit($scope);
        $GLOBALS['child']->spawn($fails);
    },
    'handler for child scopes, and the scope has its own' => static function (Scope $scope) use ($throws, $fails, $takes): void {
        $scope->setChildScopeExceptionHandler($throws);
        $scope->setExceptionHandler($takes('own handler'));
        $GLOBALS['child'] = Scope::inherit($scope);
        $GLOBALS['child']->spawn($fails);
    },
    'failure of a Future' => static function (Scope $scope) use ($throws): void {
        $scope->setExceptionHandler($throws);
        $scope->spawn(static fn() => Future::failed(new RuntimeException('first')));
    },
    'failure of a TaskGroup' => static function (Scope $scope) use ($fails, $chain): void {
        $scope->setExceptionHandler(static function ($scope, $coroutine, $e): void {
            echo 'handler: ', $e->getExceptions()[0]->getMessage(), "\n";
            throw new LogicException('second');
        });
        $group = new TaskGroup(scope: $scope);
        $group->spawn($fails);
        suspend();
    },
    'failure of a finally() handler' => static function (Scope $scope) use ($throws, $fails): void {
        $scope->setExceptionHandler($throws);
        $scope->finally($fails);
        $scope->dispose();
    },
    'failure of a finally() handler that has waited' => static function (Scope $scope) use ($throws, $fails): void {
        $scope->setExceptionHandler($throws);
        $scope->finally(static function () use ($fails): void {
            suspend();
            $fails();
        });
        $scope->dispose();
    },
    'during a shutdown' => static function (Scope $scope) use ($throws, $fails): void {
        $scope->setExceptionHandler($throws);
        $scope->spawn(static function () use ($fails): void {
            try {
                while (true) {
                    suspend();
                }
            } finally {
                throw new RuntimeException('first');
            }
        });
        suspend();
        exit(3);
    },
    /* An internal function writes its return value itself: each call has its own place for it. */
    'the call of another coroutine ends first' => static function (Scope $scope) use ($until): void {
        $calls = $ended = 0;
        $handler = static function ($scope, $coroutine, Throwable $e) use (&$calls, &$ended, $until): array {
            $calls++;

            if ($e->getMessage() === 'one') {
                $until(static function () use (&$ended): bool {
                    return $ended === 1;
                });
                echo "one goes on\n";
                throw new LogicException('second');
            }

            $ended++;
            echo "two has ended\n";
            return ['a value'];
        };
        $scope->setExceptionHandler((new ReflectionFunction($handler))->invoke(...));
        $scope->spawn(static fn() => throw new RuntimeException('one'));
        $scope->spawn(static fn() => throw new RuntimeException('two'));
    },
];

if (isset($argv[1])) {
    $scope = new Scope();
    $scripts[$argv[1]]($scope);

    return;
}

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, $name];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $output = stream_get_contents($pipes[1]);
    echo preg_replace(['/ in .*/', '/^(Stack trace:|#\d.*|  thrown|\s*)\n/m', '/^\R/m'], '', $output);
    echo 'status ', proc_close($process), "\n";
}
?>
--EXPECT--
-- nobody holds the coroutine
handler: first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- the coroutine is held: an await() after it gives its own exception
handler: first
await: first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- the handler has chained them
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- the handler throws the same one
handler
Fatal error: Uncaught RuntimeException: first
status 255
-- the same one, and the coroutine is held: an await() may still take it
handler
await: first
status 0
-- the handler of the parent takes it
handler: first
parent: second <- first
status 0
-- the handler of the parent throws too
handler: first
parent: second <- first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
Next DomainException: third
status 255
-- handler for child scopes
handler: first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- handler for child scopes, and the scope has its own
handler: first
own handler: second <- first
status 0
-- failure of a Future
handler: first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- failure of a TaskGroup
handler: first
Fatal error: Uncaught Async\CompositeException
Next LogicException: second
status 255
-- failure of a finally() handler
handler: first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- failure of a finally() handler that has waited
handler: first
Fatal error: Uncaught RuntimeException: first
Next LogicException: second
status 255
-- during a shutdown
handler: first <- Graceful shutdown
Fatal error: Uncaught Async\AsyncCancellation: Graceful shutdown
Next RuntimeException: first
Next LogicException: second
status 255
-- the call of another coroutine ends first
two has ended
one goes on
Fatal error: Uncaught RuntimeException: one
Next LogicException: second
status 255
