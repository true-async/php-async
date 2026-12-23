--TEST--
Future: the warning about an exception in a garbage cycle reads no freed memory
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\delay;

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

delay(1);
unset($service);
gc_collect_cycles();
delay(1);
echo "end\n";

?>
--EXPECTF--
%A
