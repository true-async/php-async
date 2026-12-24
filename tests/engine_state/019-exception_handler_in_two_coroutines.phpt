--TEST--
An exception handler that waits is called for the exceptions of other coroutines too
--FILE--
<?php

use function Async\{spawn, suspend};

set_exception_handler(function (Throwable $e) {
    echo 'begins: ', $e->getMessage(), "\n";
    suspend();
    echo 'ends: ', $e->getMessage(), "\n";
});

/* Nobody awaits them: their exceptions are reported when the script ends. */
$gate = new Async\FutureState();
$opened = new Async\Future($gate);
$one = spawn(function () use ($opened) {
    Async\await($opened);
    throw new Exception('one');
});
$two = spawn(function () use ($opened) {
    Async\await($opened);
    throw new Exception('two');
});
suspend();
$gate->complete(null);

while (!$one->isCompleted() || !$two->isCompleted()) {
    suspend();
}

echo "main ends\n";
?>
--EXPECT--
main ends
begins: two
begins: one
ends: two
ends: one
