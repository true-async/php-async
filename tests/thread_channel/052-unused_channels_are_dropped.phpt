--TEST--
ThreadChannel: a thread does not keep the channels nobody uses
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!is_readable('/proc/self/statm')) die('skip needs /proc/self/statm');
if (getenv('USE_ZEND_ALLOC') === '0') die('skip freed memory is kept by the allocator under test');
?>
--FILE--
<?php

use Async\ThreadChannel;

function megabytes(): int
{
    return intdiv((int) explode(' ', file_get_contents('/proc/self/statm'))[1] * 4096, 1 << 20);
}

$kept = new ThreadChannel(1);
$kept->send('kept');
$before = megabytes();

for ($i = 0; $i < 400; $i++) {
    $channel = new ThreadChannel(1);
    $channel->send(str_repeat('x', 1 << 20));
}

unset($channel);
var_dump(megabytes() - $before < 200, $kept->recv());
?>
--EXPECT--
bool(true)
string(4) "kept"
