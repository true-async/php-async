--TEST--
More coroutines at once than the system has memory mappings for: some of them fail, the process goes on
--EXTENSIONS--
posix
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') die('skip needs a limit of the address space and /proc');
if (PHP_INT_SIZE < 8) die('skip 64-bit only');
if (!function_exists('posix_setrlimit')) die('skip no posix_setrlimit()');
if (getenv('SKIP_ASAN')) die('skip ASAN reserves the address space');
?>
--INI--
fiber.stack_size=64M
--FILE--
<?php

use function Async\await;
use function Async\delay;
use function Async\spawn;

/* Room for about thirty stacks */
$pages = (int) file_get_contents('/proc/self/statm');
$limit = $pages * posix_sysconf(POSIX_SC_PAGESIZE) + (2 << 30);
posix_setrlimit(POSIX_RLIMIT_AS, $limit, $limit);

$messages = [];

for ($round = 0; $round < 3; $round++) {
    $coroutines = [];
    $scopes = [];
    $done = $failed = 0;

    for ($i = 0; $i < 1000; $i++) {
        /* As requests of a server: one that fails does not cancel the others. */
        $scopes[$i] = new Async\Scope;
        $coroutines[] = $scopes[$i]->spawn(function () use ($i) {
            delay(10);

            /* Needs one more */
            if ($i % 10 === 0) {
                (new Fiber(fn() => 1))->start();
            }

            return 1;
        });
    }

    foreach ($coroutines as $coroutine) {
        try {
            $done += await($coroutine);
        } catch (Exception $exception) {
            $failed++;
            $messages[preg_replace('/ failed: .*/', '', $exception->getMessage())] = true;
        }
    }

    var_dump($done > 0, $failed > 0, $done + $failed);
}

var_dump(array_keys($messages) === ['Fiber stack allocate']);
var_dump(await(spawn(fn() => 'after')));

?>
--EXPECT--
bool(true)
bool(true)
int(1000)
bool(true)
bool(true)
int(1000)
bool(true)
bool(true)
int(1000)
bool(true)
string(5) "after"
