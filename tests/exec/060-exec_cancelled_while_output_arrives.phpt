--TEST--
A cancelled exec() stops writing into its variables, and its command is reaped
--SKIPIF--
<?php
if (PHP_OS_FAMILY === "Windows") echo "skip POSIX shell required";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

function children(): array
{
    $children = [];
    foreach (glob('/proc/[0-9]*/stat') as $file) {
        if (preg_match('/\) (\w) ' . getmypid() . ' /', (string) @file_get_contents($file), $match)) {
            $children[] = $match[1];
        }
    }
    return $children;
}

for ($i = 0; $i < 300; $i++) {
    $command = spawn(function () {
        exec('echo a; sleep 0.002; echo b; echo c; sleep 0.002; echo d', $output, $code);
    });
    delay(1 + $i % 6);
    $command->cancel();
    try {
        await($command);
    } catch (Async\AsyncCancellation) {
    }
    // Takes the memory that the variables of the cancelled call had.
    $strings = [];
    for ($k = 0; $k < 50; $k++) {
        $strings[] = str_repeat('z', $k);
    }
}

delay(200);
echo "children left: ", count(children()), "\n";
?>
--EXPECT--
children left: 0
