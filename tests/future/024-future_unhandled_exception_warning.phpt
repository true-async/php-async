--TEST--
Future: an exception that nobody has taken ends the script
--FILE--
<?php

use Async\FutureState;
use Async\Future;

$state = new FutureState();
$future = new Future($state);

// Use finally to mark as USED (finally doesn't catch exceptions)
$chained = $future->finally(fn() => null);
$chained->ignore();

$state->error(new Exception("Test error message"));

unset($future, $state, $chained);

echo "Done\n";

?>
--EXPECTF--
Done

Fatal error: Uncaught Exception: Test error message in %s024-future_unhandled_exception_warning.php:13
Stack trace:
#0 {main}
  thrown in %s on line 13
