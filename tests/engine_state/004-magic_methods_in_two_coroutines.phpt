--TEST--
__get(), __set(), __isset() and __unset() of one object in several coroutines
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

/* A model whose relations are loaded on the first access. */
#[AllowDynamicProperties]
class Model
{
    public static array $log = [];
    public ?Closure $wait = null;

    private function pass(string $what): void
    {
        self::$log[] = $what;
        ($this->wait ?? suspend(...))();
    }

    public function __get(string $name): mixed
    {
        $this->pass("get $name");

        return "value of $name";
    }

    public function __set(string $name, mixed $value): void
    {
        $this->pass("set $name=$value");
        $this->$name = "stored $value";
    }

    public function __isset(string $name): bool
    {
        $this->pass("isset $name");

        return $name !== 'missing';
    }

    public function __unset(string $name): void
    {
        $this->pass("unset $name");
    }
}

/* The outcomes in each of $count coroutines, and what was called. */
function together(Closure $function, int $count = 2): void
{
    $model = new Model();
    Model::$log = [];
    $coroutines = [];

    for ($i = 0; $i < $count; $i++) {
        $coroutines[] = spawn($function, $model, $i);
    }

    echo implode(', ', array_map(outcome(...), $coroutines)), ' | ', implode(', ', Model::$log), "\n";
}

echo "read\n";
together(fn (Model $model) => $model->user);
together(fn (Model $model) => $model->user, 3);
together(fn (Model $model, int $i) => $model->{['user', 'order'][$i % 2]}, 4);
together(fn (Model $model) => $model->user ?? 'none');
together(fn (Model $model) => $model->missing ?? 'none');

echo "isset, empty\n";
together(fn (Model $model) => isset($model->user));
together(fn (Model $model) => empty($model->user));

echo "write\n";
together(function (Model $model, int $i) {
    $model->user = $i;

    return $model->user;
});

echo "unset\n";
together(function (Model $model) {
    unset($model->user);
});

echo "property_exists() and reflection\n";
together(fn (Model $model) => new ReflectionProperty($model, 'wait')->isReadable(null, $model));

echo "one call waits, another begins and ends meanwhile\n";
$model = new Model();
$gate = new Async\FutureState();
$opened = new Async\Future($gate);
$model->wait = fn () => await($opened);
$first = spawn(fn () => $model->user);
wait_until_blocked($first);
$model->wait = fn () => null;
var_dump($model->user, $model->order, $model->user);
$gate->complete(null);
var_dump(await($first));
?>
--EXPECT--
read
'value of user', 'value of user' | get user, get user
'value of user', 'value of user', 'value of user' | get user, get user, get user
'value of user', 'value of order', 'value of user', 'value of order' | get user, get order, get user, get order
'value of user', 'value of user' | isset user, isset user, get user, get user
'none', 'none' | isset missing, isset missing
isset, empty
true, true | isset user, isset user
false, false | isset user, isset user, get user, get user
write
'stored 0', 'stored 1' | set user=0, set user=1
unset
NULL, NULL | unset user, unset user
property_exists() and reflection
true, true | 
one call waits, another begins and ends meanwhile
string(13) "value of user"
string(14) "value of order"
string(13) "value of user"
string(13) "value of user"
