--TEST--
RemoteFuture: an autoloader, called for the value of a thread, drops the last reference to the Future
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

spl_autoload_register(static function (string $class): void {
    echo "autoload $class\n";
    $GLOBALS['future'] = null;
    $GLOBALS['state'] = null;
    eval("class $class { public \$value; }");
});

foreach (['complete', 'error'] as $method) {
    $state = new FutureState();
    $future = (new Future($state))->ignore();
    $thread = spawn_thread(static function () use ($state, $method): void {
        eval('class Payment { public $value = 5; } class Refusal extends Exception { }');
        $method === 'complete' ? $state->complete(new Payment()) : $state->error(new Refusal());
    });

    await($thread);

    for ($i = 0; $future !== null && $i < 10000; $i++) {
        delay(1);
    }

    var_dump($future);
}

echo "end\n";

?>
--EXPECT--
autoload Payment
NULL
autoload Refusal
NULL
end
