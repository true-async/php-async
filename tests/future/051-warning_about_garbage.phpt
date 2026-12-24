--TEST--
Future: the warning about an exception in a garbage cycle comes once and reads no freed memory
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 5; $i++) {
        suspend();
    }
}

class Service
{
    private ?Future $job = null;

    public function start(int $number): FutureState
    {
        $state = new FutureState();
        $this->job = (new Future($state))->map(function () use ($number): never {
            throw new RuntimeException("job $number " . str_repeat('.', 100));
        });

        return $state;
    }
}

for ($i = 1; $i <= 3; $i++) {
    $service = new Service();
    $service->start($i)->complete(1);
}

settle();
unset($service);
gc_collect_cycles();
settle();
echo "end\n";

?>
--EXPECTF--

Warning: Future was never used; %s

Warning: Unhandled exception in Future: job %d %s; use catch() or ignore() to handle. Created at %s

Warning: Future was never used; %s

Warning: Unhandled exception in Future: job %d %s; use catch() or ignore() to handle. Created at %s

Warning: Future was never used; %s

Warning: Unhandled exception in Future: job %d %s; use catch() or ignore() to handle. Created at %s
end
