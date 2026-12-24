--TEST--
RemoteFuture: values that arrive together are loaded in their order, also when the shutdown comes before their turn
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
use function Async\delay;
use function Async\graceful_shutdown;
use function Async\spawn;
use function Async\spawn_thread;
use function Async\suspend;

const CLASSES = ['First', 'Second', 'Third'];

spl_autoload_register(static function (string $class): void {
    echo "autoload $class\n";

    if ($class === 'First') {
        graceful_shutdown();
    } elseif ($class === 'Third') {
        delay(1);
        echo "not reached\n";
    }

    eval("class $class { }");
});

$states = [];

foreach (CLASSES as $class) {
    $states[$class] = new FutureState();
    $future = new Future($states[$class]);
    spawn(static function () use ($future): void {
        try {
            await($future);
        } catch (AsyncCancellation) {
        }
    });
}

suspend();

// The directory says that all the values are there: one call makes it. Whoever waits for it lets no event loop run, so
// that they come in one turn of it.
$settled = __FILE__ . '.settled.tmp';
spawn_thread(static function () use ($states, $settled): void {
    foreach ($states as $class => $state) {
        eval("class $class { }");
        $state->complete(new $class());
    }

    mkdir($settled);
});

$end = hrtime(true) + 60_000_000_000;

while (!is_dir($settled)) {
    clearstatcache();

    if (hrtime(true) > $end) {
        exit("no values in 60 seconds\n");
    }
}

rmdir($settled);
delay(1000000);

?>
--CLEAN--
<?php
@rmdir(__DIR__ . '/036-load_cancelled_before_it_starts.php.settled.tmp');
?>
--EXPECT--
autoload First
autoload Second
autoload Third
