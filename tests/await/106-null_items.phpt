--TEST--
await functions: a null item of an array is skipped, not waited for
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await_all;
use function Async\await_all_or_fail;
use function Async\await_any_of;
use function Async\await_any_of_or_fail;
use function Async\await_any_or_fail;
use function Async\await_first_success;
use function Async\spawn;
use function Async\suspend;

$task = static fn() => spawn(static function (): string {
    suspend();

    return 'task';
});

echo json_encode(await_all([$task(), null, Future::completed('ready')])), "\n";
echo json_encode(await_all_or_fail([null, $task(), null])), "\n";
echo json_encode(await_all([null, null])), "\n";
echo json_encode(await_any_or_fail([null, $task()])), "\n";
echo json_encode(await_first_success([null, $task()])), "\n";
echo json_encode(await_any_of(2, [null, $task()])), "\n";
echo json_encode(await_any_of_or_fail(2, [null, $task()])), "\n";

// A token does not make a wait out of nothing.
$never = (new Future(new FutureState()))->ignore();
echo json_encode(await_all([null, null], $never)), "\n";
echo json_encode(await_all_or_fail([null], $never)), "\n";

[$results, $errors] = await_all([null, Future::failed(new RuntimeException('failed'))->ignore()]);
echo count($results), ' ', $errors[1]->getMessage(), "\n";

?>
--EXPECT--
[{"0":"task","2":"ready"},[]]
{"1":"task"}
[[],[]]
"task"
["task",[]]
[{"1":"task"},[]]
{"1":"task"}
[[],[]]
[]
0 failed
