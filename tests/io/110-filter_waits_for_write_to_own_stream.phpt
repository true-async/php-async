--TEST--
A filter of the main script waits for a Fiber or a coroutine that writes to the filter's own stream
--FILE--
<?php

use function Async\spawn;
use function Async\await;

/* The write has started before any coroutine exists, so it excludes nobody:
 * a script that uses only Fibers must not get a deadlock from it. */
class Nested extends php_user_filter
{
    public function filter($in, $out, &$consumed, bool $closing): int
    {
        while ($bucket = stream_bucket_make_writeable($in)) {
            $consumed += $bucket->datalen;

            if ($bucket->data === 'outer') {
                ($this->params)($this->stream);
            }

            stream_bucket_append($out, $bucket);
        }

        return PSFS_PASS_ON;
    }
}

stream_filter_register('nested', 'Nested');

/* Each case needs a process of its own: the first one starts the scheduler. */
$case = $argv[1] ?? null;

if ($case === null) {
    foreach (['fiber', 'coroutine'] as $case) {
        passthru(PHP_BINARY . ' ' . getenv('TEST_PHP_EXTRA_ARGS') . ' ' . escapeshellarg(__FILE__) . ' ' . $case);
    }

    exit;
}

$handle = fopen('php://memory', 'w+');

stream_filter_append($handle, 'nested', STREAM_FILTER_WRITE, $case === 'fiber'
    ? function ($stream) {
        $fiber = new Fiber(fn() => fwrite($stream, 'inner '));
        $fiber->start();
        echo "inner: " . $fiber->getReturn() . "\n";
    }
    : function ($stream) {
        echo "inner: " . await(spawn(fn() => fwrite($stream, 'inner '))) . "\n";
    });

echo "outer: " . fwrite($handle, 'outer') . "\n";
rewind($handle);
echo "$case: " . stream_get_contents($handle) . "\n";
var_dump(fclose($handle));

?>
--EXPECT--
inner: 6
outer: 5
fiber: inner outer
bool(true)
inner: 6
outer: 5
coroutine: inner outer
bool(true)
