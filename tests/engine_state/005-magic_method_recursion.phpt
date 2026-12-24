--TEST--
A magic method that comes back to its property while other coroutines use the object
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

#[AllowDynamicProperties]
class Model
{
    public int $calls = 0;

    public function __get(string $name): mixed
    {
        $this->calls++;
        suspend();
        $again = @$this->$name;
        suspend();
        $other = $name === 'user' ? $this->order : 'end';
        suspend();

        return [$name, $again, @$this->$name, $other];
    }

    public function __set(string $name, mixed $value): void
    {
        $this->calls++;
        suspend();
        $this->$name = $value;
    }

    public function __isset(string $name): bool
    {
        $this->calls++;
        suspend();

        return isset($this->$name);
    }

    public function __unset(string $name): void
    {
        $this->calls++;
        suspend();
        unset($this->$name);
    }
}

function calls(Closure $function, int $count): string
{
    $model = new Model();
    $coroutines = [];

    for ($i = 0; $i < $count; $i++) {
        $coroutines[] = spawn($function, $model, $i);
    }

    $outcomes = array_map(fn ($coroutine) => json_encode(await($coroutine)), $coroutines);

    return $model->calls . ' calls: ' . implode(' ', $outcomes);
}

foreach ([1, 3] as $count) {
    echo "$count coroutines\n";
    echo calls(fn (Model $model) => $model->user, $count), "\n";
    echo calls(fn (Model $model) => isset($model->user), $count), "\n";
    echo calls(function (Model $model) {
        unset($model->user);
    }, $count), "\n";
    echo calls(function (Model $model, int $i) {
        $model->{"user$i"} = $i;

        return $model->{"user$i"};
    }, $count), "\n";
}

echo "an exception, a cancellation\n";

class Refusing
{
    public ?Closure $then = null;

    public function __get(string $name): string
    {
        suspend();
        $this->then?->__invoke();

        return "value of $name";
    }
}

$object = new Refusing();
$object->then = fn () => throw new Exception('refused');
$throws = spawn(fn () => $object->user);
echo outcome($throws), "\n";
$never = new Async\Future(new Async\FutureState());
$never->ignore();
$object->then = fn () => await($never);
$cancelled = spawn(fn () => $object->user);
wait_until_blocked($cancelled);
$object->then = null;
var_dump($object->user);
$cancelled->cancel(new Async\AsyncCancellation('stop'));
echo outcome($cancelled), "\n";
var_dump($object->user);
?>
--EXPECT--
1 coroutines
2 calls: ["user",null,null,["order",null,null,"end"]]
1 calls: false
1 calls: null
1 calls: 0
3 coroutines
6 calls: ["user",null,null,["order",null,null,"end"]] ["user",null,null,["order",null,null,"end"]] ["user",null,null,["order",null,null,"end"]]
3 calls: false false false
3 calls: null null null
3 calls: 0 1 2
an exception, a cancellation
Exception: refused
string(13) "value of user"
Async\AsyncCancellation: stop
string(13) "value of user"
