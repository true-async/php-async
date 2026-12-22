--TEST--
ThreadPool: a fatal error in the owner while reload() tries the bootloader ends the process
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\await;
use function Async\delay;
use function Async\spawn;

$slow = sys_get_temp_dir() . '/tp126_' . getmypid();

$pool = new ThreadPool(2, 4, bootloader: static function () use ($slow): void {
    if (is_file($slow)) {
        unlink($slow);
        usleep(400000);
    }
});

await($pool->submit(static fn() => null));
delay(200);
touch($slow);
spawn(static fn() => $pool->reload());

while (is_file($slow)) {
    delay(10);
    clearstatcache();
}

eval('class Concrete { abstract function missing(); }');
?>
--EXPECTREGEX--
(?!.*(?:process timed out|Termsig=|ThreadChannelException)).*Fatal error: [^\n]*Concrete[^\n]*missing.*
