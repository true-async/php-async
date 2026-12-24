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
// Directories say what has happened: one call makes them. Whoever waits for one lets no event loop run, so that
// isCompleted() finds the value and not the event loop.
$asked = __FILE__ . '.asked.tmp';
$settled = __FILE__ . '.settled.tmp';
$wait = <<<'PHP'
    $end = hrtime(true) + 60_000_000_000;

    while (!is_dir($directory)) {
        clearstatcache();

        if (hrtime(true) > $end) {
            echo 'nobody made ', basename($directory), " in 60 seconds\n";
            exit(1);
        }
    }

    rmdir($directory);
    PHP;
$thread = spawn_thread(static function () use ($state, $code, $asked, $settled, $wait): void {
    eval($code);
    $directory = $asked;
    eval($wait);
    $state->complete([new Answer('hello'), new Answer('world')]);
    mkdir($settled);
});
suspend();
mkdir($asked);
$directory = $settled;
eval($wait);

while (!$future->isCompleted()) {
    suspend();
}

[$first, $second] = await($future);
echo $first->text, ' ', count($first->list), ', ', $second->text, ' ', count($second->list), "\n";
await($thread);

?>
--EXPECT--
hello 20, world 20
