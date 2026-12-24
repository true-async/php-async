--TEST--
RemoteFuture: a coroutine that is cancelled while isCompleted() loads the value gets its cancellation
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\current_coroutine;
use function Async\delay;
use function Async\spawn;
use function Async\spawn_thread;
use function Async\suspend;

spl_autoload_register(static function (string $class): void {
    echo "autoload $class\n";
    delay(10000);
});

suspend();

// Directories say what has happened: one call makes them. Whoever waits for one lets no event loop run, so that
// isCompleted() finds the value and not the event loop.
const ASKED = __FILE__ . '.asked.tmp';
const SETTLED = __FILE__ . '.settled.tmp';
const WAIT_FOR = <<<'PHP'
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

function start(string $method): array
{
    $state = new FutureState();
    [$asked, $settled, $wait] = [ASKED, SETTLED, WAIT_FOR];

    return [new Future($state), spawn_thread(static function () use ($state, $method, $asked, $settled, $wait): void {
        eval('class Payment { } class Refusal extends Exception { }');
        $directory = $asked;
        eval($wait);
        $method === 'complete' ? $state->complete(new Payment()) : $state->error(new Refusal('refused'));
        mkdir($settled);
    })];
}

function ask(Future $future): void
{
    $asking = current_coroutine();
    mkdir(ASKED);
    $directory = SETTLED;
    eval(WAIT_FOR);

    // It runs as soon as the autoloader waits.
    spawn(static fn() => $asking->cancel(new AsyncCancellation('stop asking')));

    try {
        $future->isCompleted();
        echo "not reached\n";
    } catch (AsyncCancellation $e) {
        echo 'coroutine: ', $e->getMessage(), "\n";
    }
}

foreach (['complete', 'error'] as $method) {
    [$future, $thread] = start($method);
    suspend();

    try {
        await(spawn(ask(...), $future));
    } catch (AsyncCancellation) {
    }

    try {
        await($future);
    } catch (Async\ThreadTransferException $e) {
        echo 'future: ', $e->getMessage(), "\n";
    }

    await($thread);
}

?>
--CLEAN--
<?php
@rmdir(__DIR__ . '/023-cancelled_while_isCompleted_loads.php.asked.tmp');
@rmdir(__DIR__ . '/023-cancelled_while_isCompleted_loads.php.settled.tmp');
?>
--EXPECT--
autoload Payment
coroutine: stop asking
future: Failed to load the result of another thread
autoload Refusal
coroutine: stop asking
future: Refusal: refused
