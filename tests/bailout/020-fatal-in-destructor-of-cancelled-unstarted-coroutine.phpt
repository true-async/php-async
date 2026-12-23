--TEST--
Bailout: a fatal error in the destructor of an argument of a coroutine cancelled before it started
--SKIPIF--
<?php
if (getenv('USE_ZEND_ALLOC') === '0') die('skip needs the memory limit of the Zend allocator');
?>
--FILE--
<?php
/*
 * Such a coroutine ends while others are suspended or queued. The fatal error must end the script as
 * any other, with the shutdown functions run and the waiting coroutines unwound.
 */
use function Async\spawn;
use function Async\suspend;
use function Async\delay;

class Broken
{
    public function __destruct()
    {
        echo "destructor\n";
        eval('class NoBody { abstract function missing(); }');
    }
}

class Hungry
{
    public function __destruct()
    {
        echo "destructor\n";
        str_repeat('x', 100_000_000);
        echo "must not go on\n";
    }
}

class Thrower
{
    public function __destruct()
    {
        echo "destructor\n";
        throw new Exception('from the destructor');
    }
}

function cancel_unstarted(object $argument = new Broken()): void
{
    $coroutine = spawn(static function (object $argument): void {
        echo "must not start\n";
    }, $argument);
    $coroutine->cancel();
}

function in_finally_during_shutdown(string $class): void
{
    spawn(static function () use ($class): void {
        try {
            delay(1000);
        } finally {
            cancel_unstarted(new $class());
            delay(10);
            echo "the finally block is over\n";
        }
    });
    suspend();
    Async\graceful_shutdown();
    throw new Exception('ends the script');
}

$scripts = [
    'the script waits' => static function (): void {
        cancel_unstarted();
        delay(1000);
    },
    'the script is in the queue' => static function (): void {
        cancel_unstarted();
        suspend();
    },
    'the script is over' => static function (): void {
        cancel_unstarted();
    },
    'a coroutine waits' => static function (): void {
        spawn(static function (): void {
            cancel_unstarted();
            delay(1000);
            echo "must not go on\n";
        });
        delay(1000);
    },
    'a coroutine is in the queue' => static function (): void {
        spawn(static function (): void {
            cancel_unstarted();
            suspend();
            echo "must not go on\n";
        });
        delay(1000);
    },
    'a coroutine is over' => static function (): void {
        spawn(static function (): void {
            cancel_unstarted();
        });
        delay(1000);
    },
    'others wait and are queued' => static function (): void {
        spawn(static function (): void {
            delay(1000);
            echo "must not go on\n";
        });
        spawn(static function (): void {
            cancel_unstarted();
            spawn(static fn() => print("must not start either\n"));
            delay(1000);
        });
        suspend();
        suspend();
        delay(1000);
    },
    'a neighbour throws' => static function (): void {
        spawn(static function (): void {
            spawn(static function (Broken $argument): void {
                echo "must not start\n";
            }, new Broken());
            throw new Exception('nobody catches it');
        });
        delay(1000);
    },
    'the memory limit, the script waits' => static function (): void {
        cancel_unstarted(new Hungry());
        delay(1000);
    },
    'the memory limit, the script is in the queue' => static function (): void {
        cancel_unstarted(new Hungry());
        suspend();
    },
    'the memory limit, a coroutine is in the queue' => static function (): void {
        spawn(static function (): void {
            cancel_unstarted(new Hungry());
            suspend();
        });
        delay(1000);
    },
    'an exception, the script is in the queue' => static function (): void {
        cancel_unstarted(new Thrower());
        suspend();
    },
    'an exception, a coroutine is in the queue' => static function (): void {
        spawn(static function (): void {
            cancel_unstarted(new Thrower());
            suspend();
        });
        delay(1000);
    },
    'during a graceful shutdown' => static function (): void {
        in_finally_during_shutdown(Broken::class);
    },
    'an exception during a graceful shutdown' => static function (): void {
        in_finally_during_shutdown(Thrower::class);
    },
];

if (isset($argv[1])) {
    register_shutdown_function(static function (): void {
        echo "shutdown function\n";
    });
    $scripts[$argv[1]]();
    echo "end of the script\n";
    return;
}

foreach ($scripts as $name => $script) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', '-d', 'memory_limit=20M', __FILE__, $name];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $output = stream_get_contents($pipes[1]);
    echo preg_replace(['/ in .*/', '/ at .*(?= \(tried)/', '/^(Stack trace:|#\d.*)\n/m', '/^\R/m'], '', $output);
    echo 'exit code ', proc_close($process), "\n";
}
?>
--EXPECTF--
-- the script waits
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- the script is in the queue
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- the script is over
end of the script
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- a coroutine waits
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- a coroutine is in the queue
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- a coroutine is over
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- others wait and are queued
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- a neighbour throws
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
shutdown function
exit code 255
-- the memory limit, the script waits
destructor
Fatal error: Allowed memory size of 20971520 bytes exhausted%S
shutdown function
exit code 255
-- the memory limit, the script is in the queue
destructor
Fatal error: Allowed memory size of 20971520 bytes exhausted%S
shutdown function
exit code 255
-- the memory limit, a coroutine is in the queue
destructor
Fatal error: Allowed memory size of 20971520 bytes exhausted%S
shutdown function
exit code 255
-- an exception, the script is in the queue
destructor
Fatal error: Uncaught Async\AsyncCancellation: Coroutine cancelled
Next Exception: from the destructor
  thrown
shutdown function
exit code 255
-- an exception, a coroutine is in the queue
destructor
Fatal error: Uncaught Async\AsyncCancellation: Coroutine cancelled
Next Exception: from the destructor
  thrown
shutdown function
exit code 255
-- during a graceful shutdown
destructor
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
Fatal error: Uncaught Async\AsyncCancellation: Graceful shutdown
Next Exception: ends the script
  thrown
shutdown function
exit code 255
-- an exception during a graceful shutdown
destructor
the finally block is over
Fatal error: Uncaught Async\AsyncCancellation: Graceful shutdown
Next Exception: ends the script
Next Async\AsyncCancellation: Coroutine cancelled
Next Exception: from the destructor
  thrown
shutdown function
exit code 255
