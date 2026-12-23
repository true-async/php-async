--TEST--
RemoteFuture: isCompleted() loads the value once, though the autoloader waits meanwhile
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\delay;
use function Async\spawn_thread;
use function Async\suspend;

const ANSWER = 'final class Answer { public array $list = []; public function __construct(public string $text)'
    . ' { $this->list = array_fill(0, 20, $text); } }';

spl_autoload_register(static function (): void {
    delay(5);
    class_exists('Answer', false) || eval(ANSWER);
});

suspend();
$state = new FutureState();
$future = new Future($state);
$code = ANSWER;
$thread = spawn_thread(static function () use ($state, $code): void {
    eval($code);
    // The main script is busy by then, so that isCompleted() finds the value and not the event loop.
    usleep(30000);
    $state->complete([new Answer('hello'), new Answer('world')]);
});
suspend();
$end = hrtime(true) + 100_000_000;

while (hrtime(true) < $end) {
    // usleep() would let the event loop run.
}

while (!$future->isCompleted()) {
    suspend();
}

[$first, $second] = await($future);
echo $first->text, ' ', count($first->list), ', ', $second->text, ' ', count($second->list), "\n";
await($thread);

?>
--EXPECT--
hello 20, world 20
