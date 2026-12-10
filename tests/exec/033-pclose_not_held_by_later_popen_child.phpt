--TEST--
pclose() of a write pipe ends when its child exits, not held open by a later popen() child
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
?>
--FILE--
<?php

// The second child would inherit the first pipe's copy and keep cat's stdin open.
$writer = popen('cat > /dev/null', 'w');
$reader = popen('sleep 2', 'r');

$start = hrtime(true);
echo "pclose: ", pclose($writer), "\n";
$ms = intdiv(hrtime(true) - $start, 1000000);
echo $ms < 1000 ? "pclose ends at once\n" : "pclose took {$ms} ms\n";

pclose($reader);
?>
--EXPECT--
pclose: 0
pclose ends at once
