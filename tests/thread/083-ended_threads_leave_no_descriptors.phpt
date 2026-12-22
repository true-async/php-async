--TEST--
spawn_thread() — a thread closes its copies of stdin, stdout and stderr, and leaves those of the process open
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!is_dir('/proc/self/fd')) die('skip needs /proc/self/fd');
?>
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn_thread;

$run = static function (int $threads): int {
    for ($i = 0; $i < $threads; $i++) {
        await(spawn_thread(static function (): void { fwrite(STDERR, ''); fclose(STDOUT); }));
    }

    // The awaiter may be told before the thread has shut down
    $count = count(scandir('/proc/self/fd'));

    for ($i = 0; $i < 100; $i++) {
        delay(20);
        $now = count(scandir('/proc/self/fd'));

        if ($now === $count && $i > 4) {
            break;
        }

        $count = $now;
    }

    return $count;
};

$before = $run(3);
$after = $run(20);
echo "left: ", $after - $before, "\n";
var_dump(fwrite(STDOUT, "written\n"));
?>
--EXPECT--
left: 0
written
int(8)
