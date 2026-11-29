--TEST--
Cancelling a coroutine parked in a TLS fread() ends the wait at once instead of spinning
--SKIPIF--
<?php if (!extension_loaded('openssl')) die('skip openssl extension not available'); ?>
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;

[$server, $client, $peer] = tls_pair();

$reader = spawn(fn () => fread($client, 10));
wait_until_parked($reader);

$start = microtime(true);
$reader->cancel();
show_result('fread', $reader);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
fread: Async\AsyncCancellation: Coroutine cancelled
bool(true)
done
