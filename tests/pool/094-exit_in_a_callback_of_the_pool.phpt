--TEST--
Pool: exit() in a callback or a CircuitBreakerStrategy ends the coroutine that called the pool, and the script
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* The pool drops an exception of its strategy, and collects those of the destructors. An exit() unwinds with a token that is
 * held like an exception, and has to get through. */
use Async\CircuitBreakerStrategy;
use Async\Pool;
use function Async\suspend;

final class Strategy implements CircuitBreakerStrategy
{
    public function __construct(private bool $waits = false) {}

    public function reportSuccess(mixed $source): void
    {
        $this->end('reportSuccess()');
    }

    public function reportFailure(mixed $source, Throwable $error): void
    {
        $this->end('reportFailure()');
    }

    public function shouldRecover(): bool
    {
        return true;
    }

    private function end(string $name): never
    {
        echo $name, "\n";

        if ($this->waits) {
            suspend();
        }

        exit(3);
    }
}

$factory = static fn() => new stdClass();
$exits = static function (): never {
    echo "callback\n";
    exit(3);
};
$release = static function (Pool $pool, bool $waits = false): void {
    $pool->setCircuitBreakerStrategy(new Strategy($waits));
    $pool->release($pool->acquire());
};

$scripts = [
    'reportSuccess()' => static fn() => $release(new Pool($factory)),
    'reportSuccess() that waits first' => static fn() => $release(new Pool($factory), true),
    'reportFailure()' => static fn() => $release(new Pool($factory, beforeRelease: static fn() => false)),
    'reportFailure() after an exception' => static fn() => $release(new Pool($factory, beforeRelease: static fn() => throw new Exception('broken'))),
    'factory' => static fn() => (new Pool($exits))->acquire(),
    'beforeAcquire' => static fn() => (new Pool($factory, beforeAcquire: $exits, min: 1))->acquire(),
    'beforeRelease' => static function () use ($factory, $exits): void {
        $pool = new Pool($factory, beforeRelease: $exits);
        $pool->release($pool->acquire());
    },
    'destructor, release()' => static function () use ($factory, $exits): void {
        $pool = new Pool($factory, destructor: $exits, beforeRelease: static fn() => false);
        $pool->release($pool->acquire());
    },
    'beforeRelease, and the destructor throws' => static function () use ($factory, $exits): void {
        $pool = new Pool($factory, destructor: static fn() => throw new Exception('destructor'), beforeRelease: $exits);
        $pool->release($pool->acquire());
    },
    'reportFailure(), and the destructor throws' => static fn() => $release(
        new Pool($factory, destructor: static fn() => throw new Exception('destructor'), beforeRelease: static fn() => false),
    ),
    'destructor, close()' => static fn() => (new Pool($factory, destructor: $exits, min: 1))->close(),
    'destructor, the next one throws' => static function () use ($factory, $exits): void {
        $count = 0;
        $pool = new Pool($factory, destructor: static function () use ($exits, &$count): void {
            $count++ === 0 ? $exits() : throw new Exception("destructor $count");
        }, min: 2);
        $pool->close();
    },
    'destructor, the one before has thrown' => static function () use ($factory, $exits): void {
        $count = 0;
        $pool = new Pool($factory, destructor: static function () use ($exits, &$count): void {
            $count++ === 1 ? $exits() : throw new Exception("destructor $count");
        }, min: 2);
        $pool->close();
    },
    'destructor, the pool is dropped' => static function () use ($factory, $exits): void {
        $pool = new Pool($factory, destructor: $exits, min: 1);
        unset($pool);
    },
];

if (isset($argv[1])) {
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });

    try {
        $scripts[$argv[1]]();
    } catch (Throwable $e) {
        echo 'caught ', get_class($e), ': ', $e->getMessage(), "\n";
    }

    echo "must not go on\n";
    exit(100);
}

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, $name];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    echo stream_get_contents($pipes[1]), 'status ', proc_close($process), "\n";
}
?>
--EXPECT--
-- reportSuccess()
reportSuccess()
shutdown function
status 3
-- reportSuccess() that waits first
reportSuccess()
shutdown function
status 3
-- reportFailure()
reportFailure()
shutdown function
status 3
-- reportFailure() after an exception
reportFailure()
shutdown function
status 3
-- factory
callback
shutdown function
status 3
-- beforeAcquire
callback
shutdown function
status 3
-- beforeRelease
callback
shutdown function
status 3
-- destructor, release()
callback
shutdown function
status 3
-- beforeRelease, and the destructor throws
callback
shutdown function
status 3
-- reportFailure(), and the destructor throws
reportFailure()
shutdown function
status 3
-- destructor, close()
callback
shutdown function
status 3
-- destructor, the next one throws
callback
shutdown function
status 3
-- destructor, the one before has thrown
callback
shutdown function
status 3
-- destructor, the pool is dropped
callback
shutdown function
status 3
