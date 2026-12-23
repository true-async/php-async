--TEST--
iterate(): the destructor of its source can wait when the script ends during the iteration
--FILE--
<?php

use Async\Scope;
use function Async\delay;
use function Async\iterate;

final class Cursor implements Iterator
{
    private int $row = 1;

    public function current(): int
    {
        return $this->row;
    }

    public function key(): int
    {
        return $this->row;
    }

    public function next(): void
    {
        delay(300);
        $this->row++;
    }

    public function valid(): bool
    {
        return $this->row < 9;
    }

    public function rewind(): void
    {
    }

    public function __destruct()
    {
        delay(1);
        echo "closed\n";
    }
}

$scope = Scope::inherit();
$scope->spawn(static function (): void {
    iterate(new Cursor(), static function (int $row): void {
    });
});
delay(10);
unset($scope);
echo "end\n";

?>
--EXPECT--
end
closed
