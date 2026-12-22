--TEST--
Scope::cancel() and Scope::awaitAfterCancellation() refuse an object of another class
--FILE--
<?php

$scope = new Async\Scope();

try {
    $scope->awaitAfterCancellation(null, new stdClass());
} catch (TypeError $e) {
    echo $e->getMessage(), "\n";
}

try {
    $scope->cancel(new stdClass());
} catch (TypeError $e) {
    echo $e->getMessage(), "\n";
}
?>
--EXPECT--
Async\Scope::awaitAfterCancellation(): Argument #2 ($cancellation) must be of type ?Async\Awaitable, stdClass given
Async\Scope::cancel(): Argument #1 ($cancellationError) must be of type ?Async\AsyncCancellation, stdClass given
