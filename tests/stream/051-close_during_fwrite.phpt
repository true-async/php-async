--TEST--
fclose() from another coroutine wakes a parked fwrite() and the writer queued behind it
--SKIPIF--
<?php
/* Winsock (IOCP) takes a multi-MiB write into kernel buffers at once, so the
 * write never parks (see 046-write_wakes_on_peer_reset_win.phpt). */
if (PHP_OS_FAMILY === 'Windows') die('skip a write does not park on Windows');
?>
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

[$server, $client, $peer] = tcp_pair();

/* The peer never reads, so the kernel buffer fills and the write parks. */
$payload = str_repeat('z', 8 << 20);
$writer = spawn(fn () => fwrite($client, $payload));
$queued = spawn(fn () => fwrite($client, 'tail'));
wait_until_parked($writer, $queued);

$start = microtime(true);
var_dump(fclose($client));
$written = await($writer);
echo 'fwrite stopped short: ', var_export($written === false || $written < strlen($payload), true), "\n";
show_result('queued fwrite', $queued);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
bool(true)
fwrite stopped short: true
queued fwrite: false
bool(true)
done
