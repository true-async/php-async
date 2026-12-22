--TEST--
An anonymous class cannot implement Async\Awaitable, directly or through a userland interface
--FILE--
<?php

// An interface has no objects, so it may extend Awaitable.
interface Job extends Async\Awaitable {}

function is_awaitable(Job|Async\Awaitable $value): bool
{
    return $value instanceof Async\Awaitable;
}

var_dump(is_awaitable(new Async\Channel()));
Async\await_any_or_fail([new class implements Job {}]);
echo "not reached\n";
?>
--EXPECTF--
bool(true)

Fatal error: Class Job@anonymous cannot implement interface Async\Awaitable, only internal classes can; use Async\Future with Async\FutureState to complete an awaitable from PHP code in %s on line %d
