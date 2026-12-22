--TEST--
ThreadChannel: a closure that cannot be restored does not free what the rest of the message holds
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadChannel;
use function Async\await;
use function Async\spawn_thread;

class OnlyInParent
{
    public static function make(array $rows): Closure
    {
        return static fn() => $rows;
    }
}

class Box
{
    public $a = 1, $b = 2, $c = 3;
}

$rows = [str_repeat('a', 5), [1, 2, $argc]];
$channel = new ThreadChannel(2);

$thread = spawn_thread(static function () use ($channel): array {
    eval('class Box { public $a = 1, $b = 2, $c = 3; }');
    $errors = [];

    for ($i = 0; $i < 2; $i++) {
        try {
            $channel->recv();
            $errors[] = 'none';
        } catch (Throwable $e) {
            $errors[] = $e->getMessage();
        }
    }

    return [...$errors, count($channel->recv())];
});

$channel->send([$rows, OnlyInParent::make($rows), $rows]);

// This closure fails after the box it captured was loaded.
$box = new Box;
$missing = new OnlyInParent;
$message = [static fn() => [$box, $missing], $box];
for ($i = 0; $i < 20; $i++) {
    $message[] = new Box;
}
$channel->send($message);

// Each empty array is one of its own and must not count towards the nesting limit.
$empty = [];
for ($i = 0; $i < 600; $i++) {
    $empty[] = array_filter([$i], static fn() => false);
}
$channel->send($empty);

echo implode("\n", await($thread)), "\n";
?>
--EXPECTF--
Cannot restore closure scope: class "OnlyInParent" not found%S
Cannot load transferred object: class "OnlyInParent" not found
600
