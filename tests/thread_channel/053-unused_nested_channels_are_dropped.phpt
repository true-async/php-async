--TEST--
ThreadChannel: unused channels in each other's messages are dropped together
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!is_readable('/proc/self/statm')) die('skip needs /proc/self/statm');
if (getenv('USE_ZEND_ALLOC') === '0') die('skip freed memory is kept by the allocator under test');
?>
--FILE--
<?php

use Async\ThreadChannel;

const DEPTH = 20;

function megabytes(): int
{
    return intdiv((int) explode(' ', file_get_contents('/proc/self/statm'))[1] * 4096, 1 << 20);
}

function newer_around_older(): void
{
    $inner = null;

    for ($i = 0; $i < DEPTH; $i++) {
        $channel = new ThreadChannel(2);
        $channel->send(str_repeat('x', 1 << 18));
        $channel->send($inner);
        $inner = $channel;
    }
}

function older_around_newer(): void
{
    $outer = new ThreadChannel(2);

    for ($i = 0; $i < DEPTH; $i++) {
        $channel = new ThreadChannel(2);
        $channel->send(str_repeat('x', 1 << 18));
        $outer->send($channel);
        $outer = $channel;
    }
}

foreach (['newer_around_older', 'older_around_newer'] as $chain) {
    $before = megabytes();

    for ($i = 0; $i < 100; $i++) {
        $chain();
    }

    $grown = megabytes() - $before;
    echo $chain, ': ', $grown < 100 ? 'dropped' : "grown by $grown MB", "\n";
}
?>
--EXPECT--
newer_around_older: dropped
older_around_newer: dropped
