--TEST--
exec() and proc_close() work and leave no descriptor behind when STDIN is closed
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') echo "skip Linux only";
?>
--FILE--
<?php

use function Async\delay;

function descriptors(): array
{
    $descriptors = [];
    foreach (scandir('/proc/self/fd') as $fd) {
        $target = @readlink("/proc/self/fd/$fd");
        if ($target !== false && !str_starts_with($target, '/proc/')) {
            $descriptors[$fd] = $target;
        }
    }
    return $descriptors;
}

// The loop has its own descriptors; the next one is 0.
delay(1);
exec('true');
fclose(STDIN);
$before = descriptors();

for ($i = 0; $i < 3; $i++) {
    exec('sleep 0.02; echo line; exit 7', $output, $code);
    echo end($output), " $code ", proc_close(proc_open('sleep 0.02; exit 8', [], $pipes)), "\n";
}

echo json_encode(array_diff_assoc(descriptors(), $before)), "\n";
?>
--EXPECT--
line 7 8
line 7 8
line 7 8
[]
