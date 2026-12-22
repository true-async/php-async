--TEST--
pcntl_signal(SIG_IGN) called while Async\signal() waits for the signal stays in force after the wait
--EXTENSIONS--
pcntl
posix
--SKIPIF--
<?php
ob_start();
phpinfo(INFO_GENERAL);
// Without them the reactor does not learn of pcntl_signal().
if (!str_contains(ob_get_clean(), "Zend Signal Handling => enabled")) echo "skip Zend signals required";
?>
--FILE--
<?php

use Async\Signal;
use function Async\await;
use function Async\delay;
use function Async\signal;

$state = new Async\FutureState();
$stop = (new Async\Future($state))->ignore();
$wait = signal(Signal::SIGTERM, $stop);
delay(10);
pcntl_signal(SIGTERM, SIG_IGN);
$state->complete(null);
try {
    await($wait);
} catch (Async\AsyncCancellation) {
}
delay(10);
posix_kill(getmypid(), SIGTERM);
delay(50);
echo "alive\n";
?>
--EXPECT--
alive
