--TEST--
TaskGroup: destructors of the results may wait when the last task drops the group
--FILE--
<?php

use Async\TaskGroup;

use function Async\delay;
use function Async\spawn;

class Slow
{
    public function __construct(public string $name) {}

    public function __destruct()
    {
        echo "begins $this->name\n";
        delay(2);
        echo "ends $this->name\n";
    }
}

$group = new TaskGroup();
$group->spawn(fn($argument) => new Slow('result'), new Slow('argument'));
$group->close();
unset($group);
delay(500);
echo "end\n";

?>
--EXPECT--
begins argument
ends argument
begins result
ends result
end
