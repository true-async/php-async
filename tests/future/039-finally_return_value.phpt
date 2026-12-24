--TEST--
Future: what the callback of finally() returns is dropped once, also when the Future has failed
--FILE--
<?php

use Async\Future;
use function Async\await;

final class Returned
{
    public function __construct(private string $name)
    {
    }

    public function __destruct()
    {
        echo "dropped: {$this->name}\n";
    }
}

$sources = [
    'completed' => static fn() => Future::completed('value'),
    'failed' => static fn() => Future::failed(new RuntimeException('failed')),
];

foreach ($sources as $name => $source) {
    $future = $source()->finally(static fn() => new Returned($name));

    try {
        echo await($future), "\n";
    } catch (RuntimeException $e) {
        echo $e->getMessage(), "\n";
    }

    $future = $source()->finally(static fn() => [new Returned("$name, in an array")]);

    try {
        echo await($future), "\n";
    } catch (RuntimeException $e) {
        echo $e->getMessage(), "\n";
    }
}
?>
--EXPECT--
dropped: completed
value
dropped: completed, in an array
value
dropped: failed
failed
dropped: failed, in an array
failed
