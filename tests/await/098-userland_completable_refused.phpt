--TEST--
A userland class cannot implement Async\Completable: it has no event to wait for
--FILE--
<?php

echo "start\n";

if (true) {
    class CanComplete implements Async\Completable
    {
        public function cancel(?Async\AsyncCancellation $cancellation = null): void {}
        public function isCompleted(): bool { return true; }
        public function isCancelled(): bool { return true; }
    }
}

Async\await(new CanComplete());
echo "not reached\n";
?>
--EXPECTF--
start

Fatal error: Class CanComplete cannot implement interface Async\Completable, only internal classes can; use Async\Future with Async\FutureState to complete an awaitable from PHP code in %s on line %d
