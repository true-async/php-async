--TEST--
Scope: a coroutine whose closure holds the last reference to its scope keeps its result
--FILE--
<?php

use Async\AsyncCancellation;
use Async\Coroutine;
use Async\Scope;
use function Async\await;
use function Async\delay;
use function Async\suspend;

function start_with_closure(Closure $body): Coroutine
{
    $scope = new Scope();

    return $scope->spawn(static function () use ($scope, $body): mixed {
        return $body();
    });
}

function start_with_variable(Closure $body): Coroutine
{
    $registry = new ArrayObject([new Scope()]);

    return $registry[0]->spawn(static function () use ($registry, $body): mixed {
        $scope = $registry[0];
        unset($registry[0]);

        return $body();
    });
}

function serve(ArrayObject $registry, Closure $body): mixed
{
    $scope = $registry[0];
    unset($registry[0]);

    return $body();
}

function start_with_variable_of_helper(Closure $body): Coroutine
{
    $registry = new ArrayObject([new Scope()]);

    return $registry[0]->spawn(static function () use ($registry, $body): mixed {
        return serve($registry, $body);
    });
}

function show(Coroutine $coroutine): void
{
    try {
        var_dump(await($coroutine));
    } catch (Throwable $exception) {
        echo $exception::class, ': ', $exception->getMessage(), ', previous: ',
            get_debug_type($exception->getPrevious()), "\n";
    }

    echo $coroutine->isCancelled() ? "cancelled\n" : "not cancelled\n";
}

final class Worker
{
    private Scope $scope;

    public function __construct()
    {
        $this->scope = new Scope();
    }

    public function start(): Coroutine
    {
        return $this->scope->spawn($this->run(...));
    }

    private function run(): string
    {
        return 'value';
    }

    public function __destruct()
    {
        delay(10000);
    }
}

final class Session
{
    private ?Scope $scope;

    public function __construct()
    {
        $this->scope = new Scope();
    }

    public function start(): Coroutine
    {
        return $this->scope->spawn($this->run(...));
    }

    private function run(): string
    {
        return 'value';
    }

    public function __destruct()
    {
        $this->scope = null;
    }
}

foreach ([start_with_closure(...), start_with_variable(...)] as $start) {
    show($start(static fn(): string => 'value'));
    show($start(static fn() => throw new RuntimeException('from the body')));

    $coroutine = $start(static fn() => delay(10000));
    suspend();
    $coroutine->cancel(new AsyncCancellation('mine'));
    show($coroutine);
}

echo "left through a helper function\n";
show(start_with_variable_of_helper(static fn() => throw new RuntimeException('from the body')));
$coroutine = start_with_variable_of_helper(static fn() => delay(10000));
suspend();
$coroutine->cancel(new AsyncCancellation('mine'));
show($coroutine);

echo "released by a destructor\n";
show((new Session())->start());

echo "cancelled in a destructor\n";
$coroutine = (new Worker())->start();
suspend();
suspend();
$coroutine->cancel(new AsyncCancellation('mine'));
show($coroutine);
?>
--EXPECT--
string(5) "value"
not cancelled
RuntimeException: from the body, previous: null
not cancelled
Async\AsyncCancellation: mine, previous: null
cancelled
string(5) "value"
not cancelled
RuntimeException: from the body, previous: null
not cancelled
Async\AsyncCancellation: mine, previous: null
cancelled
left through a helper function
RuntimeException: from the body, previous: null
not cancelled
Async\AsyncCancellation: mine, previous: null
cancelled
released by a destructor
string(5) "value"
not cancelled
cancelled in a destructor
Async\AsyncCancellation: mine, previous: null
cancelled
