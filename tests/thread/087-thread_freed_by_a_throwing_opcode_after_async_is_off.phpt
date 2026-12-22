--TEST--
Thread: an exception is caught when it frees a Thread whose finally handler has a destructor that throws and catches
--EXTENSIONS--
session
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread() not available');
?>
--INI--
session.save_path=
session.gc_probability=0
session.cache_limiter=
--FILE--
<?php
/* The session is written when async is off already, so the finally handlers of the Thread are dropped,
 * and what they captured is destroyed, while the Error is on its way. */

use function Async\await;
use function Async\spawn;
use function Async\spawn_thread;

function task(): Closure
{
    return static fn() => 1;
}

class Captured
{
    public function __destruct()
    {
        try {
            throw new Exception('inner');
        } catch (Exception) {
            echo "the destructor has caught its own\n";
        }
    }
}

class Kept
{
    public static ?object $thread = null;

    public static function take(): ?object
    {
        [$thread, self::$thread] = [self::$thread, null];

        return $thread;
    }
}

class Late
{
    public function __destruct()
    {
        spawn(static function (): void {
            $captured = new Captured();
            $thread = spawn_thread(task());
            $thread->finally(static function () use ($captured): void {});
            await($thread);
            Kept::$thread = $thread;
        });
    }
}

class Handler extends SessionHandler
{
    public function open($path, $name): bool { return true; }
    public function close(): bool { return true; }
    public function read($id): string|false { return ''; }
    public function create_sid(): string { return 'abc'; }

    public function write($id, $data): bool
    {
        var_dump(Kept::$thread !== null);

        try {
            Kept::take()->missing();
        } catch (Error $error) {
            echo $error->getMessage(), "\n";
        }

        return true;
    }
}

session_set_save_handler(new Handler(), false);
session_start();
$_SESSION['a'] = 1;
$late = new Late();
echo "end\n";
?>
--EXPECT--
end
bool(true)
the destructor has caught its own
Call to undefined method Async\Thread::missing()
