--TEST--
stream_set_blocking() on a stream imported into ext/sockets keeps a later socket_write() from blocking the thread
--SKIPIF--
<?php
if (!extension_loaded('sockets')) {
    die('skip sockets extension not available');
}
?>
--FILE--
<?php

require_once __DIR__ . '/../stream/close_helper.inc';

use function Async\spawn;
use function Async\await;

[$server, $client, $peer] = tcp_pair();
$socket = socket_import_stream($client);

/* The first async write switches the shared descriptor to non-blocking mode. */
var_dump(await(spawn(fn () => socket_write($socket, 'x'))));

stream_set_blocking($client, false);
stream_set_blocking($client, true);

/* The peer never reads. A write that blocked in send() would stop the whole
 * thread, and the main coroutine would never get past the wait below. */
$writer = spawn(function () use ($socket) {
    $chunk = str_repeat('w', 64 << 10);

    for ($written = 0; $written < (64 << 20); $written += $result) {
        $result = @socket_write($socket, $chunk);

        if (!$result) {
            return $result;
        }
    }

    return 'buffer never filled';
});

wait_until_parked($writer);
echo "main coroutine runs while the writer is parked\n";

$writer->cancel();
show_result('writer', $writer);
echo "done\n";
?>
--EXPECT--
int(1)
main coroutine runs while the writer is parked
writer: Async\AsyncCancellation: Coroutine cancelled
done
