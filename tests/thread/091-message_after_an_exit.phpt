--TEST--
spawn_thread(): exit() ends the coroutines of the thread too, and the awaiter is told what ended it
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (getenv('USE_ZEND_ALLOC') === '0') die('skip Zend MM disabled');
?>
--INI--
memory_limit=32M
display_errors=0
log_errors=0
--FILE--
<?php
/* An exit() and the memory limit unwind with a token that is held like an exception. It has no class that the awaiter could
 * load, so the awaiter gets a text. */
use function Async\await;
use function Async\spawn_thread;

$tell = static function (string $name, Async\Thread $thread): void {
    try {
        await($thread);
        echo "must not return\n";
    } catch (Async\ThreadTransferException $e) {
        echo "$name: ", $e->getMessage(), "\n";
    }
};

$tell('exit()', spawn_thread(static function (): void {
    exit(1);
}));
$tell('exit() in the bootloader', spawn_thread(static fn() => 1, bootloader: static function (): void {
    exit(1);
}));
$tell('exit() beside a coroutine', spawn_thread(static function (): void {
    $started = false;
    Async\spawn(static function () use (&$started): void {
        $started = true;

        try {
            Async\delay(10000);
            echo "must not go on\n";
        } finally {
            echo "finally\n";
        }
    });

    while (!$started) {
        Async\suspend();
    }

    exit(1);
}));
$tell('memory limit', spawn_thread(static fn() => strlen(str_repeat('x', 100_000_000))));
?>
--EXPECTF--
exit(): The thread was terminated via exit()
exit() in the bootloader: The thread was terminated via exit()
finally
exit() beside a coroutine: The thread was terminated via exit()
memory limit: Allowed memory size of 33554432 bytes exhausted%s
