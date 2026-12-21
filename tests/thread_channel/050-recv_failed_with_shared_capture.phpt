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

$rows = [str_repeat('a', 5), [1, 2, $argc]];
$channel = new ThreadChannel(2);

$thread = spawn_thread(static function () use ($channel): array {
    try {
        $channel->recv();
        $error = 'none';
    } catch (Throwable $e) {
        $error = $e->getMessage();
    }

    return [$error, count($channel->recv())];
});

$channel->send([$rows, OnlyInParent::make($rows), $rows]);

// Each empty array is one of its own and must not count towards the nesting limit.
$empty = [];
for ($i = 0; $i < 600; $i++) {
    $empty[] = array_filter([$i], static fn() => false);
}
$channel->send($empty);

[$error, $count] = await($thread);
echo $error, "\n", $count, "\n";
?>
--EXPECTF--
Cannot restore closure scope: class "OnlyInParent" not found%S
600
