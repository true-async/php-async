--TEST--
fclose() from another coroutine ends a TLS handshake parked on a silent peer
--SKIPIF--
<?php if (!extension_loaded('openssl')) die('skip openssl extension not available'); ?>
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

/* The server accepts and never answers, so the client parks in the handshake. */
$server = stream_socket_server('tcp://127.0.0.1:0');
$address = stream_socket_get_name($server, false);
$held = [];
$acceptLoop = spawn(function () use ($server, &$held) {
    while ($connection = @stream_socket_accept($server, 5)) {
        $held[] = $connection;
    }
});

$raw = stream_socket_client('tcp://' . $address, $errno, $errstr, 5);
$handshake = spawn(fn () => @stream_socket_enable_crypto($raw, true, STREAM_CRYPTO_METHOD_TLS_CLIENT));
wait_until_parked($acceptLoop, $handshake);

$start = microtime(true);
var_dump(fclose($raw));
show_result('enable_crypto', $handshake);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
fclose($server);
await($acceptLoop);
echo "done\n";
?>
--EXPECT--
bool(true)
enable_crypto: false
bool(true)
done
