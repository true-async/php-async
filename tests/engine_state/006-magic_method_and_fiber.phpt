--TEST--
A Fiber started in a magic method belongs to its call
--FILE--
<?php

use function Async\{await, spawn, suspend};

class Model
{
    public int $calls = 0;

    public function __get(string $name): mixed
    {
        $this->calls++;
        $fiber = new Fiber(function () use ($name) {
            $first = @$this->$name;
            Fiber::suspend('yield');

            return [$first, @$this->$name, @$this->other];
        });
        $fiber->start();
        $between = @$this->$name;
        $fiber->resume();

        return $name === 'other' ? 'end' : [$between, $fiber->getReturn()];
    }
}

$model = new Model();
echo json_encode($model->user), ' ', $model->calls, "\n";

$model = new Model();
$coroutine = spawn(fn () => $model->user);
echo json_encode(await($coroutine)), ' ', $model->calls, "\n";
?>
--EXPECT--
[null,[null,null,"end"]] 2
[null,[null,null,"end"]] 2
