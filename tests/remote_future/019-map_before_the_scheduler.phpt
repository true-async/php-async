--TEST--
RemoteFuture: map() as the first thing a script does, completed by a thread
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
use function Async\spawn_thread;

$state = new FutureState();
$mapped = (new Future($state))->map(static fn(string $value): string => "mapped $value");
$thread = spawn_thread(static function () use ($state): void {
    $state->complete('value');
});
echo await($mapped), "\n";
await($thread);

?>
--EXPECT--
mapped value
