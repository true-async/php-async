--TEST--
A handle closed under a parked read looks like any closed resource, to the reader and to the closer
--FILE--
<?php

require_once __DIR__ . '/close_helper.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

/* What userland sees of a closed stream handle, as one comparable line. */
function describe($handle): string
{
    $seen = [gettype($handle), var_export(is_resource($handle), true), get_resource_type($handle)];
    foreach (['feof', 'fclose', 'fwrite', 'fstat'] as $function) {
        try {
            $function === 'fwrite' ? fwrite($handle, 'x') : $function($handle);
            $seen[] = "$function ok";
        } catch (\Throwable $e) {
            $seen[] = get_class($e);
        }
    }

    return implode(' ', $seen);
}

[$server, $client, $peer] = tcp_pair();
[$server2, $plain, $peer2] = tcp_pair();
fclose($plain);
$expected = describe($plain);

$reader = spawn(function () use ($client, $expected) {
    $result = fread($client, 10);

    return var_export($result, true) . ', as a plain closed handle: ' . var_export(describe($client) === $expected, true);
});
delay(30);

var_dump(fclose($client));
show_result('reader', $reader);
echo 'closer side, as a plain closed handle: ', var_export(describe($client) === $expected, true), "\n";
echo $expected, "\n";
unset($client);
echo "done\n";
?>
--EXPECT--
bool(true)
reader: 'false, as a plain closed handle: true'
closer side, as a plain closed handle: true
resource (closed) false Unknown TypeError TypeError TypeError TypeError
done
