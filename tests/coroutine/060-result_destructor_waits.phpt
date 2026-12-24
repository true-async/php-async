--TEST--
Coroutine: a destructor of a result that nobody took may wait
--FILE--
<?php

use function Async\await_any_or_fail;
use function Async\delay;
use function Async\spawn;

class Slow
{
    public function __construct(public string $name) {}

    public function __destruct()
    {
        echo "begins $this->name\n";
        delay(2);
        echo "ends $this->name\n";
    }
}

spawn(fn() => new Slow('result'));
delay(500);

spawn(fn() => ['nested' => [(object) ['property' => new Slow('nested result')]]]);
delay(500);

spawn(function () {
    $generator = (function () {
        try {
            yield 1;
        } finally {
            echo "begins finally of a generator\n";
            delay(2);
            echo "ends finally of a generator\n";
        }
    })();
    $generator->current();

    return $generator;
});
delay(500);

/* The await is over by the time the second one ends. */
var_dump(await_any_or_fail([
    spawn(fn() => 1),
    spawn(function () { delay(2); return new Slow('late result'); }),
]));
delay(500);

echo "end\n";

?>
--EXPECT--
begins result
ends result
begins nested result
ends nested result
begins finally of a generator
ends finally of a generator
int(1)
begins late result
ends late result
end
