--TEST--
RemoteFuture: map() as the first thing a script does, completed by a thread when the main script is over
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!function_exists('Async\spawn_thread')) die('skip spawn_thread not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\spawn_thread;

$state = new FutureState();
$mapped = (new Future($state))
    ->map(static function (string $value): string {
        echo "mapped $value\n";
        return $value;
    })
    ->finally(static function (): void {
        echo "finally\n";
    });
$mapped->ignore();
$thread = spawn_thread(static function () use ($state): void {
    usleep(20000);
    $state->complete('value');
});
echo "end\n";

?>
--EXPECT--
end
mapped value
finally
