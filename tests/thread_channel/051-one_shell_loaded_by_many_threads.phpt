--TEST--
ThreadChannel: a channel survives being captured once and loaded by several threads, or by none
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\ThreadChannel;
use Async\ThreadPool;
use function Async\await;
use function Async\spawn_thread;

echo "-- the bootloader is loaded by every worker\n";
$channel = new ThreadChannel(8);
$pool = new ThreadPool(3, 0, static function () use ($channel) {
    $GLOBALS['channel'] = $channel;
    $channel->send('up');
});
for ($i = 0; $i < 3; $i++) {
    echo $channel->recv(), "\n";
}
echo await($pool->submit(static fn() => 'task')), "\n";
$pool->close();
Async\delay(100);
$channel->send('still alive');
echo $channel->recv(), "\n";

echo "-- in a failed message, twice in one message, in a message nobody receives\n";
$carrier = new ThreadChannel(4);
try {
    $carrier->send([$channel, STDIN]);
} catch (Error $e) {
    echo $e->getMessage(), "\n";
}
$carrier->send([$channel, $channel]);
$carrier->send($channel);
[$first, $second] = $carrier->recv();
var_dump($first === $second);
unset($carrier);

$first->send('through the received one');
unset($first, $second);
echo await(spawn_thread(static fn() => $channel->recv())), "\n";
$channel->send('still alive');
echo $channel->recv(), "\n";

echo "-- a long chain of channels, each in a message of the one before\n";
$head = new ThreadChannel(1);
await(spawn_thread(static function () use ($head) {
    for ($tail = $head, $i = 0; $i < 20000; $i++, $tail = $next) {
        $next = new ThreadChannel(1);
        $tail->send([$i, $next]);
    }
}));
[, $next] = $head->recv();
await(Async\spawn(static function () use (&$next) {
    $next = null;
}));
echo "dropped\n";
?>
--EXPECT--
-- the bootloader is loaded by every worker
up
up
up
task
still alive
-- in a failed message, twice in one message, in a message nobody receives
Cannot transfer a resource between threads
bool(true)
through the received one
still alive
-- a long chain of channels, each in a message of the one before
dropped
