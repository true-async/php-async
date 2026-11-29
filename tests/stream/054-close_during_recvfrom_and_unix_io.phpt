--TEST--
fclose() wakes stream_socket_recvfrom() on UDP and fgets()/fwrite() on a UNIX socket pair
--SKIPIF--
<?php if (PHP_OS_FAMILY === 'Windows') die('skip no UNIX sockets'); ?>
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

$udp = stream_socket_server('udp://127.0.0.1:0', $errno, $errstr, STREAM_SERVER_BIND);
$receiver = spawn(fn () => stream_socket_recvfrom($udp, 100, 0, $from));

$pair = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, 0);
$reader = spawn(fn () => fgets($pair[0]));
$payload = str_repeat('y', 16 << 20);
$writer = spawn(fn () => fwrite($pair[1], $payload));
wait_until_parked($receiver, $reader, $writer);

$start = microtime(true);
var_dump(fclose($udp), fclose($pair[0]), fclose($pair[1]));
show_result('recvfrom', $receiver);
show_result('fgets', $reader);
$written = await($writer);
echo 'fwrite stopped short: ', var_export($written === false || $written < strlen($payload), true), "\n";
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
bool(true)
bool(true)
bool(true)
recvfrom: false
fgets: false
fwrite stopped short: true
bool(true)
done
