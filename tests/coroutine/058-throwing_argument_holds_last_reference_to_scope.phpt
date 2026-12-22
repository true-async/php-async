--TEST--
Coroutine: cancelled before it started, it keeps the exception of an argument's destructor that ends its scope too
--FILE--
<?php
/*
 * The destructor throws, then the scope the object owns goes and cancels the coroutine again, its
 * cancellation merged with the exception of the destructor. That exception must not be dropped.
 */
use Async\AsyncCancellation;
use Async\Coroutine;
use Async\Scope;
use function Async\delay;
use function Async\graceful_shutdown;

class Service
{
    private Scope $scope;

    public function __construct(private string $name)
    {
        $this->scope = new Scope();
    }

    public function start_with_argument(): Coroutine
    {
        return $this->scope->spawn(static fn (Service $service) => 1, $this);
    }

    public function start_with_closure(): Coroutine
    {
        return $this->scope->spawn(function () {
            return $this->name;
        });
    }

    public function __destruct()
    {
        throw new Exception("{$this->name}: flush failed");
    }
}

function show(?Throwable $e): void
{
    for (; $e !== null; $e = $e->getPrevious()) {
        echo '  ', $e::class, ': ', $e->getMessage(), "\n";
    }
}

foreach (['start_with_argument', 'start_with_closure'] as $start) {
    echo "$start\n";
    $coroutine = (new Service($start))->$start();
    $coroutine->cancel(new AsyncCancellation('mine'));
    try {
        \Async\await($coroutine);
    } catch (Throwable $e) {
        show($e);
    }
}

echo "graceful shutdown\n";
$coroutine = (new Service('shutdown'))->start_with_argument();
graceful_shutdown();
try {
    delay(20);
} catch (Throwable $e) {
    echo $e->getMessage(), "\n";
}
show($coroutine->getException());
?>
--EXPECT--
start_with_argument
  Exception: start_with_argument: flush failed
  Async\AsyncCancellation: Scope is being disposed due to object destruction
  Async\AsyncCancellation: mine
start_with_closure
  Exception: start_with_closure: flush failed
  Async\AsyncCancellation: Scope is being disposed due to object destruction
  Async\AsyncCancellation: mine
graceful shutdown
  Exception: shutdown: flush failed
  Async\AsyncCancellation: Scope is being disposed due to object destruction
  Async\AsyncCancellation: Graceful shutdown
