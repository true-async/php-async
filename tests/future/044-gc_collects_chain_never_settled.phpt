--TEST--
Future: a chain whose FutureState went without settling is collected with all it holds
--FILE--
<?php

use Async\Future;
use Async\FutureState;

class Service
{
    private ?FutureState $state;
    private ?Future $last;

    public function __construct()
    {
        $this->state = new FutureState();
        $this->last = (new Future($this->state))->map(fn($value) => $this)->finally(fn() => $this)->ignore();
    }

    public function __destruct()
    {
        echo "service freed\n";
    }
}

$service = new Service();
gc_collect_cycles();
echo "in use\n";
unset($service);
gc_collect_cycles();
echo "end\n";

?>
--EXPECT--
in use
service freed
end
