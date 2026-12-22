--TEST--
ThreadPool: a fatal error in the owner while reload() waits for busy workers ends the process
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
?>
--FILE--
<?php

use Async\ThreadPool;
use function Async\delay;
use function Async\spawn;

$pool = new ThreadPool(2, 4);

foreach ([500000, 600000] as $microseconds) {
    $pool->submit(static function (int $microseconds): void { usleep($microseconds); }, $microseconds);
}

delay(100);
spawn(static fn() => $pool->reload());
delay(100);

eval('class Concrete { abstract function missing(); }');
?>
--EXPECTREGEX--
(?!.*(?:process timed out|Termsig=|ThreadChannelException)).*Fatal error: [^\n]*Concrete[^\n]*missing.*
