--TEST--
ThreadPool: destructors of the arguments and the result of a task may wait in the worker
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\ThreadPool;

use function Async\await;
use function Async\delay;

file_put_contents(__DIR__ . '/destructor_of_result_waits.inc', <<<'PHP'
<?php
class Slow
{
    public static array $log = [];

    public function __construct(public string $name) {}

    public function __destruct()
    {
        self::$log[] = "begins $this->name";
        Async\delay(2);
        self::$log[] = "ends $this->name";
    }
}
PHP);

foreach ([0, 4] as $concurrency) {
    $pool = new ThreadPool(1, concurrency: $concurrency);

    await($pool->submit(function (string $file) {
        require_once $file;
        Async\spawn(fn($argument) => new Slow('result of a coroutine'), new Slow('argument'));
        Async\delay(500);

        return null;
    }, __DIR__ . '/destructor_of_result_waits.inc'));

    require_once __DIR__ . '/destructor_of_result_waits.inc';
    $result = await($pool->submit(fn() => new Slow('result')));
    echo get_class($result), "\n";
    delay(500);
    print_r(await($pool->submit(fn() => Slow::$log)));
    $pool->close();
}

?>
--CLEAN--
<?php
@unlink(__DIR__ . '/destructor_of_result_waits.inc');
?>
--EXPECT--
Slow
Array
(
    [0] => begins argument
    [1] => ends argument
    [2] => begins result of a coroutine
    [3] => ends result of a coroutine
    [4] => begins result
    [5] => ends result
)
Slow
Array
(
    [0] => begins argument
    [1] => ends argument
    [2] => begins result of a coroutine
    [3] => ends result of a coroutine
    [4] => begins result
    [5] => ends result
)
