--TEST--
Future: the callbacks behind one that waits are called when it is done
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\delay;

$state = new FutureState();
$source = new Future($state);
$last = [];

for ($i = 1; $i <= 3; $i++) {
    $last[] = $source
        ->map(static function (int $value) use ($i): int {
            delay(3 * $i);
            return $value * $i;
        })
        ->map(static function (int $value): int {
            delay(2);
            return $value;
        })
        ->map(static fn(int $value): string => "got $value");
}

$state->complete(10);

foreach ($last as $future) {
    echo await($future), "\n";
}

?>
--EXPECT--
got 10
got 20
got 30
