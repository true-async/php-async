--TEST--
Future: an error that nobody takes is reported once, by the last Future of the chain
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\suspend;

$state = new FutureState();
$tail = (new Future($state))->map(static fn($value) => $value)->map(static fn($value) => $value);
$state->error(new RuntimeException('lost'));

for ($i = 0; $i < 5; $i++) {
    suspend();
}

unset($state, $tail);
echo "end\n";

?>
--EXPECTF--
Warning: Future was never used; call await(), map(), catch(), finally() or ignore() to suppress this warning. Created at %s041-unhandled_failure_reported_once.php:8 in %s on line %d

Warning: Unhandled exception in Future: lost; use catch() or ignore() to handle. Created at %s041-unhandled_failure_reported_once.php:8 in %s on line %d
end
