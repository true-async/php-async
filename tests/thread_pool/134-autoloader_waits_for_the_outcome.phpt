--TEST--
ThreadPool: autoloaders that wait, for the outcome of a task and for its arguments
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\await;
use function Async\delay;

const CLASSES = [
    'Argument' => 'class Argument { public $value = 1; }',
    'Payment' => 'class Payment { public $value; }',
    'Refusal' => 'class Refusal extends Exception { }',
    'Mapped' => 'class Mapped { public $value; }',
];

eval(CLASSES['Argument']);

$code = CLASSES;
$autoload = static function (string $class) use ($code): void {
    delay(5);
    eval($code[$class]);
};
spl_autoload_register($autoload);
$bootloader = static function () use ($autoload): void {
    spl_autoload_register($autoload);
};

foreach ([false, true] as $coroutine) {
    $pool = new ThreadPool(2, bootloader: $bootloader, coroutine: $coroutine);

    $payment = await($pool->submit(static function (Argument $argument): Payment {
        $payment = new Payment();
        $payment->value = $argument->value + 1;

        return $payment;
    }, new Argument()));
    echo get_class($payment), ' ', $payment->value, "\n";

    try {
        await($pool->submit(static function (): void {
            throw new Refusal('refused');
        }));
    } catch (Refusal $e) {
        echo get_class($e), ' ', $e->getMessage(), "\n";
    }

    foreach ($pool->map([1, 2, 3], static function (int $value): Mapped {
        // Not by the autoloader: a class is unknown to other coroutines of the worker while that waits.
        class_exists('Mapped', false) || eval('class Mapped { public $value; }');
        $mapped = new Mapped();
        $mapped->value = $value;

        return $mapped;
    }) as $mapped) {
        echo get_class($mapped), ' ', $mapped->value, "\n";
    }

    $pool->close();
}

?>
--EXPECT--
Payment 2
Refusal refused
Mapped 1
Mapped 2
Mapped 3
Payment 2
Refusal refused
Mapped 1
Mapped 2
Mapped 3
