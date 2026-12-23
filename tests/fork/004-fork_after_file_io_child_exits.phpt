--TEST--
pcntl_fork() after file I/O: the child exits, with work of its own on the thread pool and without
--EXTENSIONS--
pcntl
posix
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
?>
--ENV--
LSAN_OPTIONS=detect_leaks=0
--FILE--
<?php

// LeakSanitizer is off: in a child of a child it prints a warning for every thread of the parent that the fork left out.

$file = __DIR__ . '/004-fork_after_file_io_child_exits.tmp';

// Reads and writes of a file go through the thread pool of libuv.
file_put_contents($file, 'parent');

function child(string $name, Closure $work): void {
    $pid = pcntl_fork();
    if ($pid === 0) {
        $work();
        exit(7);
    }
    for ($i = 0; $i < 1000; $i++) {
        if (pcntl_waitpid($pid, $status, WNOHANG) === $pid) {
            echo "$name: exit code ", pcntl_wexitstatus($status), "\n";
            return;
        }
        usleep(10000);
    }
    echo "$name: does not exit\n";
    posix_kill($pid, SIGKILL);
    pcntl_waitpid($pid, $status);
}

child('idle child', static function () {});
child('child with file I/O', static function () use ($file) {
    file_put_contents($file, file_get_contents($file) . ' and child');
});
child('child of a child', static function () {
    child('grandchild', static function () {});
});

echo file_get_contents($file), "\n";

?>
--CLEAN--
<?php
@unlink(__DIR__ . '/004-fork_after_file_io_child_exits.tmp');
?>
--EXPECT--
idle child: exit code 7
child with file I/O: exit code 7
grandchild: exit code 7
child of a child: exit code 7
parent and child
