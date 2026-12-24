--TEST--
RemoteFuture: the Future and its FutureState are dropped while a waiting autoloader loads the value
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
    delay(5);
    gc_collect_cycles();
    eval("class $class { public \$list; public function __destruct() { echo \"destroy $class\\n\"; } }");
    $GLOBALS['loaded'] = true;
});

$loaded = false;
$state = new FutureState();
$future = (new Future($state))->ignore();
$thread = spawn_thread(static function () use ($state): void {
    eval('class Payment { public $list = [1, 2, 3]; }');
    $state->complete(new Payment());
});

await($thread);

while (!$loaded) {
    delay(1);
}

var_dump($future);

?>
--EXPECT--
autoload Payment
destroy Payment
NULL
