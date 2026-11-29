--TEST--
A stream closed during stream_select() comes back readable, with and without a timeout
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

[$server, $client, $peer] = tcp_pair();
[$server2, $idle, $peer2] = tcp_pair();

/* One stream in the set: the select has to end when it is closed. */
$single = spawn(function () use ($client) {
    $read = [$client];
    $write = $except = null;
    $ready = stream_select($read, $write, $except, null);

    return $ready . ' ready, closed one returned: ' . var_export(isset($read[0]) && $read[0] === $client, true);
});

/* Two streams: the idle one stays out, the closed one is reported under its key. */
$multi = spawn(function () use ($peer, $idle) {
    $read = ['idle' => $idle, 'closed' => $peer];
    $write = $except = null;
    $ready = stream_select($read, $write, $except, 5);

    return $ready . ' ready, keys: ' . implode(',', array_keys($read));
});
delay(30);

$start = microtime(true);
var_dump(fclose($client), fclose($peer));
show_result('single', $single);
show_result('multi', $multi);
var_dump(microtime(true) - $start < WOKEN_WITHIN);
echo "done\n";
?>
--EXPECT--
bool(true)
bool(true)
single: '1 ready, closed one returned: true'
multi: '1 ready, keys: closed'
bool(true)
done
