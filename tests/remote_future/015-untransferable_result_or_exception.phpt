--TEST--
RemoteFuture: a result or an exception that cannot be transferred still settles the future
--INI--
zend.exception_ignore_args=0
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadPool')) die('skip ThreadPool not available');
?>
--FILE--
<?php

use Async\Future;
use Async\FutureState;
use function Async\await;
use function Async\spawn_thread;

$cases = [
    'result' => static function (FutureState $state): string {
        $state->complete(fopen('php://memory', 'r'));

        return 'returned';
    },
    'exception with a stream in its trace' => static function (FutureState $state): string {
        try {
            (static function ($stream) {
                throw new LogicException('failed', 4);
            })(fopen('php://memory', 'r'));
        } catch (LogicException $e) {
            $state->error($e);

            // The trace of the source is as it was.
            return get_debug_type($e->getTrace()[0]['args'][0]);
        }
    },
    'result that can be transferred' => static function (FutureState $state): string {
        $state->complete(['value' => 1]);

        return 'returned';
    },
];

foreach ($cases as $name => $case) {
    $state = new FutureState();
    $future = new Future($state);
    $thread = spawn_thread(static fn() => $case($state));

    try {
        $result = json_encode(await($future));
    } catch (Throwable $e) {
        $result = $e::class.": {$e->getMessage()}, code {$e->getCode()}";
    }

    echo "$name: $result; the other thread: ", await($thread), "\n";
}
?>
--EXPECT--
result: Error: Cannot transfer a resource between threads, code 0; the other thread: returned
exception with a stream in its trace: LogicException: failed, code 4; the other thread: resource (stream)
result that can be transferred: {"value":1}; the other thread: returned
