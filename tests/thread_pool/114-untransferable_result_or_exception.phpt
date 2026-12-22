--TEST--
ThreadPool: a result or an exception that cannot be transferred still settles the task with an error
--INI--
zend.exception_ignore_args=0
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\await;

class OnlyInParent
{
    public $value = 1;
}

class Facade
{
    public static function __callStatic(string $name, array $arguments): string
    {
        return $name;
    }
}

$onlyInParent = new OnlyInParent;

// An autoloader that throws from a callback: the closure is in the trace.
$bootloader = static function (): void {
    spl_autoload_register(static function (string $class): void {
        array_map(static function ($dir) use ($class) {
            throw new LogicException("no $class in $dir");
        }, ['src']);
    });
};

$tasks = [
    'closure in the trace' => static function () {
        eval('function fail_closure(callable $c) { throw new RuntimeException("task failed", 7); }
              function work() {
                  $o = new class { function refused() { return function () {}; } };
                  fail_closure($o->refused());
              }');
        work();
    },
    'resource in the trace' => static function () {
        eval('function fail_resource($r) { throw new RuntimeException("task failed", 8, new LogicException("cause")); }');
        fail_resource(fopen('php://memory', 'r'));
    },
    'an exception that is its own previous' => static function () {
        eval('function fail_circle($r) { $e = new Exception("circle"); $e->__construct("circle", 0, $e); throw $e; }');
        fail_circle(fopen('php://memory', 'r'));
    },
    'class unknown here in the trace' => static function () {
        eval('class Job {} function run(Job $job) { throw new RuntimeException("task failed", 9); }');
        run(new Job);
    },
    'class unknown here in the previous exception' => static function () {
        eval('class DriverError extends Exception {}');
        throw new RuntimeException('query failed', 5, new DriverError('connection refused'));
    },
    'class unknown here in the result' => static function () {
        return new Job;
    },
    'resource in the exception' => static function () {
        eval('class ErrorWithStream extends Exception { public $stream; }');
        $e = new ErrorWithStream('with a stream');
        $e->stream = fopen('php://memory', 'r');
        throw $e;
    },
    'resource in the result' => static fn() => ['data' => 1, 'stream' => fopen('php://memory', 'r')],
    'class unknown to the worker' => static fn() => $onlyInParent->value,
    'built-in function' => 'strtoupper',
    'magic method' => ['Facade', 'get'],
    'null' => static fn() => null,
];

// A failed load must not shut the other coroutines down.
$other = Async\spawn(static function (): string {
    Async\delay(50);

    return 'other coroutine finished';
});

$pool = new ThreadPool(1, 0, $bootloader);

foreach ($tasks as $name => $task) {
    try {
        $result = json_encode(await($pool->submit($task)));
    } catch (Throwable $e) {
        $result = $e::class.": {$e->getMessage()}, code {$e->getCode()}";
        if ($e->getPrevious() === $e) {
            $result .= ', its own previous';
        } elseif ($e->getPrevious() !== null) {
            $result .= ', previous '.$e->getPrevious()->getMessage();
        }
    }
    echo "$name: $result\n";
}

echo await($other), "\n";
?>
--EXPECT--
closure in the trace: RuntimeException: task failed, code 7
resource in the trace: RuntimeException: task failed, code 8, previous cause
an exception that is its own previous: Exception: circle, code 0, its own previous
class unknown here in the trace: RuntimeException: task failed, code 9
class unknown here in the previous exception: RuntimeException: query failed, code 5
class unknown here in the result: Async\ThreadTransferException: Failed to load the result of another thread, code 0, previous Cannot load transferred object: class "Job" not found
resource in the exception: Async\ThreadTransferException: ErrorWithStream: with a stream, code 0
resource in the result: Error: Cannot transfer a resource between threads, code 0
class unknown to the worker: LogicException: no OnlyInParent in src, code 0
built-in function: Async\ThreadPoolException: Failed to create task snapshot, code 0, previous Cannot transfer closure to another thread: strtoupper() is a built-in function, wrap it in a closure
magic method: Async\ThreadPoolException: Failed to create task snapshot, code 0, previous Cannot transfer closure to another thread: the callable is a magic method, wrap it in a closure
null: null
other coroutine finished
