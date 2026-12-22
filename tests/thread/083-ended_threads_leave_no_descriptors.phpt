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
use function Async\spawn_thread;

$run = static function (int $threads): int {
    for ($i = 0; $i < $threads; $i++) {
        await(spawn_thread(static function () use ($i): void {
            if ($i % 2) {
                fclose(STDOUT);
            }
        }));
    }

    // Only what leads where 0, 1 and 2 lead: libc opens a file of its own while a thread ends
    $target = static fn(string $fd): string => (string) @readlink("/proc/self/fd/$fd");

    return count(array_intersect(array_map($target, scandir('/proc/self/fd')), array_map($target, ['0', '1', '2'])));
};

if (($argv[1] ?? '') !== 'child') {
    // The same with files in place of what the test runs with
    $files = [tempnam(sys_get_temp_dir(), 't83'), tempnam(sys_get_temp_dir(), 't83')];
    $child = proc_open(
        [PHP_BINARY, '-n', __FILE__, 'child'],
        [['file', '/dev/null', 'r'], ['file', $files[0], 'w'], ['file', $files[1], 'w']],
        $pipes,
    );
    proc_close($child);
    echo 'child: ', file_get_contents($files[0]), file_get_contents($files[1]);
    array_map(unlink(...), $files);
}

$before = $run(3);
echo 'left: ', $run(20) - $before, "\n";
var_dump(fwrite(STDOUT, "written\n"));
?>
--EXPECT--
child: left: 0
written
int(8)
left: 0
written
int(8)
