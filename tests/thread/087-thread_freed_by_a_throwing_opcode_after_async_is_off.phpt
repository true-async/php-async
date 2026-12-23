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
/* A fatal error marks every object as destructed, so the Thread keeps its finally handler until it is freed:
 * by the session write handler, when async is off already, while the Error is on its way. */

use function Async\await;
use function Async\spawn_thread;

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
    public static ?stdClass $box = null;

    public static function take(): ?object
    {
        [$thread, self::$thread] = [self::$thread, null];

        return $thread;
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
        // Made after the fatal error, or its destructor would count as called.
        Kept::$box->captured = new Captured();
        Kept::$box = null;
        echo "only the Thread holds it\n";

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
$box = Kept::$box = new stdClass();
$thread = Kept::$thread = spawn_thread(static fn() => 1);
$thread->finally(static function () use ($box): void {
    echo "must not run\n";
});
await($thread);
unset($box, $thread);
echo "end\n";
eval('class NoBody { abstract function body(); }');
?>
--EXPECTF--
end

Fatal error: Class NoBody declares abstract method body() and must therefore be declared abstract in %s on line %d%A
only the Thread holds it
the destructor has caught its own
Call to undefined method Async\Thread::missing()
