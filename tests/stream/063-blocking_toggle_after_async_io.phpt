--TEST--
stream_set_blocking() off and on again after async I/O keeps a later write from blocking the thread
--INI--
default_socket_timeout=-1
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;

[$server, $client, $peer] = tcp_pair();

/* The first async write switches the OS socket to non-blocking mode. */
var_dump(await(spawn(fn () => fwrite($client, 'x'))));

stream_set_blocking($client, false);
stream_set_blocking($client, true);

/* The peer never reads. A write that blocked in send() would stop the whole
 * thread, and the main coroutine would never get past the wait below. */
$writer = spawn(function () use ($client) {
    $chunk = str_repeat('w', 64 << 10);

    for ($written = 0; $written < (64 << 20); $written += $result) {
        $result = fwrite($client, $chunk);

        /* A write the close woke may still report the bytes it sent first. */
        if (!$result || !is_resource($client)) {
            return 'stopped';
        }
    }

    return 'buffer never filled';
});

wait_until_parked($writer);
echo "main coroutine runs while the writer is parked\n";

fclose($client);
echo 'writer: ', await($writer), "\n";
echo "done\n";
?>
--EXPECT--
int(1)
main coroutine runs while the writer is parked
writer: stopped
done
