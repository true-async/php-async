--TEST--
TaskSet: map() on a Future that got no task is settled when the set goes at the end of the script
--FILE--
<?php

use Async\TaskSet;
use function Async\await;

$set = new TaskSet();
$set->spawn(static fn() => 'a');
$first = $set->joinNext();
$second = $set->joinNext();
$mapped = $second->catch(static function (Throwable $e): void {
    echo $e->getMessage(), "\n";
})->ignore();
echo await($first), "\n";
echo "end\n";
?>
--EXPECT--
a
end
The TaskSet is closed and has no tasks left
