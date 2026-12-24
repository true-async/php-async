--TEST--
RemoteFuture: an autoloader that waits is called for the constant behind an enum case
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
    delay(5);
    eval("class $class { const CLUBS = 'c'; }");
});

eval("enum Suit: string { case Clubs = Letters::CLUBS; case Spades = 's'; }");

$state = new FutureState();
$future = new Future($state);
$thread = spawn_thread(static function () use ($state): void {
    eval("enum Suit: string { case Clubs = 'c'; case Spades = 's'; }");
    $state->complete([Suit::Spades, Suit::Clubs]);
});

[$spades, $clubs] = await($future);
var_dump($spades === Suit::Spades, $clubs === Suit::Clubs, $clubs->value);
await($thread);

?>
--EXPECT--
autoload Letters
bool(true)
bool(true)
string(1) "c"
