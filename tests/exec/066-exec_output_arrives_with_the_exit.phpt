--TEST--
exec() keeps output that the reactor sees together with the exit of the command
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip POSIX shell required";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

$lost = 0;
for ($round = 0; $round < 5; $round++) {
    $commands = [];
    for ($i = 0; $i < 60; $i++) {
        $commands[$i] = spawn(fn () => exec("echo line; echo $i"));
    }
    delay(1);
    // Busy until the commands have ended, so output and exit are both ready.
    for ($end = hrtime(true) + 150_000_000; hrtime(true) < $end;);
    foreach ($commands as $i => $command) {
        $lost += await($command) === (string) $i ? 0 : 1;
    }
}
echo "lost: $lost\n";
?>
--EXPECT--
lost: 0
