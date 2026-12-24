--TEST--
RemoteFuture: a coroutine that is cancelled while isCompleted() loads the value leaves it to the others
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

$cancelled = false;

spl_autoload_register(static function (string $class) use (&$cancelled): void {
    echo "autoload $class\n";

    while (!$cancelled) {
        delay(1);
    }

    eval("class $class { public \$value; }");
});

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

suspend();
$state = new FutureState();
$future = new Future($state);
$thread = spawn_thread(static function () use ($state, $asked, $settled, $wait): void {
    eval('class Payment { public $value = 5; }');
    $directory = $asked;
    eval($wait);
    $state->complete(new Payment());
    mkdir($settled);
});

$waiting = spawn(static fn() => await($future));
suspend();

$asking = spawn(static function () use ($future, $asked, $settled, $wait, &$cancelled): void {
    $self = current_coroutine();
    mkdir($asked);
    $directory = $settled;
    eval($wait);

    // They run as soon as the autoloader waits.
    spawn(static function () use ($future): void {
        var_dump($future->isCompleted());
    });
    spawn(static fn() => $self->cancel(new AsyncCancellation('stop asking')));

    try {
        $future->isCompleted();
        echo "not reached\n";
    } catch (AsyncCancellation $e) {
        echo 'asking: ', $e->getMessage(), "\n";
        $cancelled = true;
    }
});

try {
    await($asking);
} catch (AsyncCancellation) {
}

$payment = await($waiting);
echo 'waiting: ', $payment->value, "\n";
await($thread);

?>
--CLEAN--
<?php
@rmdir(__DIR__ . '/027-cancelled_poller_leaves_the_value.php.asked.tmp');
@rmdir(__DIR__ . '/027-cancelled_poller_leaves_the_value.php.settled.tmp');
?>
--EXPECT--
autoload Payment
asking: stop asking
bool(true)
waiting: 5
