--TEST--
Bailout: a fatal error in a finally handler or in a callback of iterate()
--FILE--
<?php
/*
 * Handlers and callbacks run in coroutines that an iterator spawns from a microtask. The microtask
 * may still be queued when one of them ends in a fatal error, and must not spawn another.
 */
use Async\Scope;
use function Async\await_all;
use function Async\delay;
use function Async\iterate;
use function Async\spawn;

class BrokenValid extends ArrayIterator
{
    public function valid(): bool
    {
        eval('class NoBody { abstract function missing(); }');
    }
}

$fatal = static function (): void {
    eval('class NoBody { abstract function missing(); }');
};

$scripts = [
    'finally() of a coroutine' => static function () use ($fatal): void {
        spawn(static fn() => 1)->finally($fatal);
    },
    'finally() of a coroutine cancelled before it started' => static function () use ($fatal): void {
        $coroutine = spawn(static fn() => 1);
        $coroutine->finally($fatal);
        $coroutine->cancel();
    },
    'finally() of a scope' => static function () use ($fatal): void {
        $scope = new Scope();
        $scope->finally($fatal);
        $scope->spawn(static fn() => 1);
        delay(1000);
    },
    'a finally handler waits' => static function () use ($fatal): void {
        spawn(static fn() => 1)->finally(static fn() => delay(1000));
        delay(10);
        $fatal();
    },
    'iterate()' => static function () use ($fatal): void {
        iterate([1, 2, 3, 4], static function (int $value) use ($fatal): void {
            delay(5);
            $value === 2 && $fatal();
        }, 2);
    },
    'an iterator given to await_all()' => static function () use ($fatal): void {
        await_all(new CallbackFilterIterator(new InfiniteIterator(new ArrayIterator([1])), $fatal));
    },
    'valid() of an iterator given to await_all()' => static function (): void {
        await_all(new BrokenValid());
    },
];

if (isset($argv[1])) {
    $scripts[$argv[1]]();
    delay(1000);
    echo "must not go on\n";
    return;
}

foreach ($scripts as $name => $script) {
    echo "-- $name\n";
    $command = [PHP_BINARY, '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', __FILE__, $name];
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $output = stream_get_contents($pipes[1]);
    echo preg_replace(['/ in .*/', '/^(Stack trace:|#\d.*)\n/m', '/^\R/m'], '', $output);
    echo 'exit code ', proc_close($process), "\n";
}
?>
--EXPECT--
-- finally() of a coroutine
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
-- finally() of a coroutine cancelled before it started
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
-- finally() of a scope
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
-- a finally handler waits
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
-- iterate()
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
-- an iterator given to await_all()
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
-- valid() of an iterator given to await_all()
Fatal error: Class NoBody declares abstract method missing() and must therefore be declared abstract
exit code 255
