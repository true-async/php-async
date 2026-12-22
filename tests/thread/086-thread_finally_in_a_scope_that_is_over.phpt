--TEST--
Thread: finally handlers are not put into a scope that only iterate() still holds or that ended as its dispose timer fired
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread() not available');
?>
--FILE--
<?php
/* A scope that only iterate() still holds has given back the reference it starts with. A child scope that
 * ends in it disposes it again, and that took the reference of iterate(). */

use Async\Scope;
use function Async\await;
use function Async\current_context;
use function Async\delay;
use function Async\iterate;
use function Async\spawn_thread;
use function Async\suspend;

function thread(string $name): object
{
    $thread = spawn_thread(static fn() => 1);
    $thread->finally(static function () use ($name): void {
        echo "finally of $name\n";
    });
    await($thread);

    return $thread;
}

echo "iterate()\n";
$ready = false;
iterate([1], static function () use (&$ready): void {
    $thread = spawn_thread(static fn() => 1);
    $thread->finally(static function () use (&$ready): void {
        current_context()->set('thread', thread('the thread in the context'));
        $ready = true;
        suspend();
    });
    await($thread);
    unset($thread);

    while (!$ready) {
        suspend();
    }
});
delay(10);

echo "disposeAfterTimeout()\n";
$outer = new Scope();
$outer->finally(static function (): void {
    echo "finally of the scope\n";
});
$inner = Scope::inherit($outer);
$kept = null;
$inner->spawn(static function () use (&$kept): void {
    $kept = thread('the thread');

    try {
        delay(10000);
    } finally {
        delay(5);
    }
});
delay(200);
$other = new Scope();
$outer->cancel();
suspend();
$other->spawn(static function () use (&$kept): void {
    delay(5);
    $kept = null;
});
suspend();
$outer->disposeAfterTimeout(5);
usleep(20000); // the timer and the delays end in one tick
delay(20);
unset($inner, $outer);
delay(5);

echo "end\n";
?>
--EXPECT--
iterate()
finally of the thread in the context
disposeAfterTimeout()
finally of the scope
finally of the thread
end
