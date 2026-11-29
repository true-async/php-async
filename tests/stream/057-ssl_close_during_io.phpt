--TEST--
fclose() wakes TLS fread(), fgets(), fwrite() and a TLS accept parked on the closed streams
--SKIPIF--
<?php if (!extension_loaded('openssl')) die('skip openssl extension not available'); ?>
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

[$server, $client, $peer] = tls_pair();
[$server2, $client2, $peer2] = tls_pair();

$reader = spawn(fn () => fread($client2, 10));
$lineReader = spawn(fn () => fgets($peer2));
$payload = str_repeat('x', 8 << 20);
$writer = spawn(fn () => fwrite($peer, $payload));
$acceptor = spawn(fn () => @stream_socket_accept($server, 30));
wait_until_parked($reader, $lineReader, $writer, $acceptor);

$start = microtime(true);
var_dump(fclose($client2), fclose($peer2), fclose($peer), fclose($server));
show_result('fread', $reader);
show_result('fgets', $lineReader);
$written = await($writer);
echo 'fwrite stopped short: ', var_export($written === false || $written < strlen($payload), true), "\n";
show_result('accept', $acceptor);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
bool(true)
bool(true)
bool(true)
bool(true)
fread: false
fgets: false
fwrite stopped short: true
accept: false
bool(true)
done
