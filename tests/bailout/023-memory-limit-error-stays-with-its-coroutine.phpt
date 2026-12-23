--TEST--
A memory-limit error ends the coroutine that passed the limit, not the one that runs next
--EXTENSIONS--
fileinfo
--INI--
fatal_error_backtraces=1
memory_limit=32M
--FILE--
<?php
/* finfo loads its database of 7 MB in C code and then waits for the file, so the coroutine is suspended before
 * the VM has seen the error. The error was then raised in the coroutine that ran next. */
use function Async\delay;
use function Async\spawn;

function innocent(): void
{
    for ($i = 0; $i < 30; $i++) {
        delay(1);
    }
}

function hungry(): void
{
    $ballast = str_repeat('x', 26 * 1024 * 1024);
    $type = (new finfo(FILEINFO_MIME_TYPE))->file(__FILE__);
    echo "unreachable: $type ", strlen($ballast), "\n";
}

spawn(innocent(...));
spawn(hungry(...));
?>
--EXPECTF--
Fatal error: Allowed memory size of 33554432 bytes exhausted%s in %s on line %d
Stack trace:
#0 %s: finfo->file('%s')
#1 {main}
