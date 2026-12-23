--TEST--
await_first_success() and await_any_of() return with enough results, the other coroutines go on
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\await_any_of;
use function Async\await_first_success;
use function Async\spawn;
use function Async\suspend;

function gated(FutureState $gate, string $result): Async\Coroutine
{
    return spawn(static function () use ($gate, $result): string {
        await(new Future($gate));

        return $result;
    });
}

$calls = [
    'await_first_success' => static fn(array $items) => await_first_success($items),
    'await_any_of' => static fn(array $items) => await_any_of(1, $items),
];

foreach ($calls as $name => $call) {
    echo "== $name\n";

    // The gate opens only after the call has returned: waiting for the slow coroutine would be a deadlock.
    $gate = new FutureState();
    $slow = gated($gate, 'slow');
    echo json_encode($call([Future::completed('ready'), $slow])), "\n";
    var_dump($slow->isCompleted(), $slow->isCancelled());
    $gate->complete(null);
    echo await($slow), "\n";

    // A result that comes later, with an error before it.
    $gate = new FutureState();
    $slow = gated($gate, 'slow');
    $failed = spawn(static fn() => throw new RuntimeException('failed'));
    $quick = spawn(static function (): string {
        suspend();

        return 'quick';
    });
    [$result, $errors] = $call([$slow, $failed, $quick]);
    echo json_encode($result), ' ', $errors[1]->getMessage(), ' ', count($errors), "\n";
    $gate->complete(null);
    echo await($slow), "\n";

    // An item that never ends beside the others.
    $gate = new FutureState();
    $slow = gated($gate, 'slow');
    $never = (new Future(new FutureState()))->ignore();
    echo json_encode($call([Future::completed('ready'), $never, $slow])), "\n";
    $gate->complete(null);
    echo await($slow), "\n";
}

?>
--EXPECT--
== await_first_success
["ready",[]]
bool(false)
bool(false)
slow
"quick" failed 1
slow
["ready",[]]
slow
== await_any_of
[["ready"],[]]
bool(false)
bool(false)
slow
{"2":"quick"} failed 1
slow
[["ready"],[]]
slow
