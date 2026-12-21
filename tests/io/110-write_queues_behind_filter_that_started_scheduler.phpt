--TEST--
A write queues behind the main script's write whose filter made the first Async call
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\suspend;

/* The main script takes the write side before any coroutine exists and keeps it
 * as the main coroutine: nobody enters the filter until it has left. */
class Tracer extends php_user_filter
{
    public static $second = null;

    public function filter($in, $out, &$consumed, bool $closing): int
    {
        $data = '';

        while ($bucket = stream_bucket_make_writeable($in)) {
            $consumed += $bucket->datalen;
            $data .= $bucket->data;
            stream_bucket_append($out, $bucket);
        }

        if ($data !== '') {
            echo "enter $data\n";

            if (self::$second === null) {
                self::$second = spawn(fn() => fwrite($GLOBALS['handle'], 'second'));

                for ($i = 0; $i < 5; $i++) {
                    suspend();
                }
            }

            echo "leave $data\n";
        }

        return PSFS_PASS_ON;
    }
}

stream_filter_register('tracer', 'Tracer');

$handle = fopen('php://memory', 'w+');
stream_filter_append($handle, 'tracer', STREAM_FILTER_WRITE);

echo "first: " . fwrite($handle, 'first') . "\n";
echo "second: " . await(Tracer::$second) . "\n";

rewind($handle);
echo stream_get_contents($handle), "\n";
var_dump(fclose($handle));

?>
--EXPECT--
enter first
leave first
first: 5
enter second
leave second
second: 6
firstsecond
bool(true)
