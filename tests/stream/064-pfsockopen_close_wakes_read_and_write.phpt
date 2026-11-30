--TEST--
fclose() of a persistent socket wakes a parked fread() and a parked fwrite() on it at once
--INI--
default_socket_timeout=60
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

$server = stream_socket_server('tcp://127.0.0.1:0');
[$host, $port] = explode(':', stream_socket_get_name($server, false));

$client = pfsockopen($host, (int) $port);
$peer = stream_socket_accept($server);

/* The peer neither writes nor reads: the read waits for data, the writes
 * fill the buffers and then wait for room. A persistent socket is not
 * switched to non-blocking mode for a write; the writer parks instead of
 * blocking the thread only because a finite socket timeout makes send() not
 * wait on POSIX, and Windows leaves the socket non-blocking after connect. */
$reader = spawn(fn () => fread($client, 10));
wait_until_parked($reader);

$writer = spawn(function () use ($client) {
    $chunk = str_repeat('w', 64 << 10);

    for ($written = 0; $written < (64 << 20); $written += $result) {
        $result = fwrite($client, $chunk);

        if (!$result) {
            return $result;
        }
    }

    return 'buffer never filled';
});
wait_until_parked($writer);

$start = microtime(true);
var_dump(fclose($client));
show_result('fread', $reader);
echo 'fwrite stopped: ', var_export(!await($writer), true), "\n";
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
bool(true)
fread: false
fwrite stopped: true
bool(true)
done
