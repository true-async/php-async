--TEST--
__get() ends in a fiber of another extension that __set() has resumed, then the script waits
--EXTENSIONS--
zend_test
--FILE--
<?php

use function Async\delay;

class Magic
{
    public $fiber;

    public function __get(string $name): string
    {
        _ZendTestFiber::suspend();
        return $name;
    }

    public function __set(string $name, mixed $value): void
    {
        $this->fiber->resume();
        $this->fiber = null;
    }
}

$one = new Magic;
$two = new Magic;
$two->fiber = new _ZendTestFiber(function () use ($one): void {
    var_dump($one->first);
});
$two->fiber->start();
$two->second = 2;

/* Takes the marks off the magic calls that still run: there is none. */
delay(1);
echo "end\n";

?>
--EXPECT--
string(5) "first"
end
