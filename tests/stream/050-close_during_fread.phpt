--TEST--
fclose() from another coroutine wakes a parked fread() and the reader queued behind it
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

[$server, $client, $peer] = tcp_pair();

$reader = spawn(fn () => fread($client, 10));
$queued = spawn(fn () => fgets($client));
wait_until_parked($reader, $queued);

$start = microtime(true);
var_dump(fclose($client));
show_result('fread', $reader);
show_result('fgets', $queued);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
bool(true)
fread: false
fgets: false
bool(true)
done
