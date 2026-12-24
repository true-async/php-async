--TEST--
RemoteFuture: an autoloader, called for the value of a thread, waits for the value of another thread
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

$futures = [];
$threads = [];

spl_autoload_register(static function (string $class) use (&$futures): void {
    echo "autoload $class\n";

    if ($class === 'First') {
        // Its own Future is not settled before it returns.
        var_dump($futures['First']->isCompleted());
        $second = await($futures['Second']);
        echo 'in the autoloader: ', $second->value, "\n";
    }

    delay(1);
    eval("class $class { public \$value; }");
});

$start = static function (string $class) use (&$futures, &$threads): void {
    $state = new FutureState();
    $futures[$class] = new Future($state);
    $threads[] = spawn_thread(static function () use ($state, $class): void {
        eval("class $class { public \$value = '$class'; }");
        $state->complete(new $class());
    });
};

$start('First');
$start('Second');
echo await($futures['First'])->value, "\n";
array_map(await(...), $threads);

?>
--EXPECTREGEX--
autoload (First\nbool\(false\)\nautoload Second\n|Second\nautoload First\nbool\(false\)\n)in the autoloader: Second\nFirst
