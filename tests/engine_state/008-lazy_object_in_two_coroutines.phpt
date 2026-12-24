--TEST--
A lazy object that several coroutines need is initialized once, and none of them sees it half done
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

class Service
{
    public int $id = 0;
    public $host = 'default';
    public ?array $options;

    public function __construct()
    {
        global $calls;
        $calls++;
        $this->host = 'db';
        suspend();
        $this->options = ['a' => 1];
        suspend();
        $this->host .= '.local';
    }

    public function describe(): string
    {
        return "$this->host/" . json_encode($this->options);
    }
}

$class = new ReflectionClass(Service::class);
$kinds = [
    'ghost' => fn () => $class->newLazyGhost(fn ($object) => $object->__construct()),
    'proxy' => fn () => $class->newLazyProxy(fn () => new Service()),
];
$uses = [
    'read' => fn ($object) => $object->host,
    'method' => fn ($object) => $object->describe(),
    'write' => function ($object) {
        $object->host .= '!';

        return strlen($object->host) > 8;
    },
    'isset' => fn ($object) => isset($object->options['a']),
    'unset' => function ($object) {
        unset($object->options);

        return $object->host;
    },
    'foreach' => function ($object) {
        foreach ($object as $name => $value) {
            $values[] = "$name=" . json_encode($value);
        }

        return implode(' ', $values);
    },
    /* Does not initialize: the object is still lazy. */
    'cast' => fn ($object) => json_encode((array) $object),
    'clone' => fn ($object) => (clone $object)->describe(),
    'json' => fn ($object) => json_encode($object),
    'compare' => fn ($object) => $object == new Service(),
    'serialize' => fn ($object) => unserialize(serialize($object))->describe(),
    'reflection' => fn ($object) => new ReflectionProperty(Service::class, 'host')->getValue($object),
    'initialize' => fn ($object) => $class->initializeLazyObject($object)->describe(),
];

foreach ($kinds as $kind => $make) {
    echo "$kind\n";

    foreach ($uses as $name => $use) {
        $object = $make();
        $calls = 0;
        $first = spawn($uses['method'], $object);
        $others = [spawn($use, $object), spawn($use, $object)];
        $outcomes = array_map(outcome(...), [$first, ...$others]);
        $extra = $name === 'compare' ? 2 : 0;
        echo "$name: ", implode(', ', array_slice($outcomes, 1)), $calls - $extra === 1 ? '' : " called $calls times", "\n";
    }
}

echo "what the object looks like meanwhile\n";
$gate = new Async\FutureState();
$opened = new Async\Future($gate);
$object = $class->newLazyGhost(function ($object) use ($opened) {
    $object->host = 'half';
    $object->id++;
    await($opened);
    $object->options = [];
});
new ReflectionProperty(Service::class, 'id')->setRawValueWithoutLazyInitialization($object, 7);
$first = spawn(fn () => $object->describe());
wait_until_blocked($first);
var_dump($object->id, $class->isUninitializedLazyObject($object));
$object->id = 20;
var_dump($object);
$marks = spawn(fn () => $class->markLazyObjectAsInitialized($object)->describe());
$skips = spawn(function () use ($object) {
    new ReflectionProperty(Service::class, 'host')->skipLazyInitialization($object);

    return $object->host;
});
$resets = spawn(function () use ($class, $object) {
    $class->resetAsLazyGhost($object, function ($object) {
        $object->__construct();
    });

    return $object->describe();
});
wait_until_blocked($marks, $skips, $resets);
gc_collect_cycles();
$gate->complete(null);
echo outcome($first), ' ', outcome($marks), ' ', outcome($skips), ' ', outcome($resets), "\n";
var_dump($object->id);
?>
--EXPECTF--
ghost
read: 'db.local', 'db.local'
method: 'db.local/{"a":1}', 'db.local/{"a":1}'
write: true, true
isset: true, true
unset: 'db.local', 'db.local'
foreach: 'id=0 host="db.local" options={"a":1}', 'id=0 host="db.local" options={"a":1}'
cast: '[]', '[]'
clone: 'db.local/{"a":1}', 'db.local/{"a":1}'
json: '{"id":0,"host":"db.local","options":{"a":1}}', '{"id":0,"host":"db.local","options":{"a":1}}'
compare: true, true
serialize: 'db.local/{"a":1}', 'db.local/{"a":1}'
reflection: 'db.local', 'db.local'
initialize: 'db.local/{"a":1}', 'db.local/{"a":1}'
proxy
read: 'db.local', 'db.local'
method: 'db.local/{"a":1}', 'db.local/{"a":1}'
write: true, true
isset: true, true
unset: 'db.local', 'db.local'
foreach: 'id=0 host="db.local" options={"a":1}', 'id=0 host="db.local" options={"a":1}'
cast: '[]', '[]'
clone: 'db.local/{"a":1}', 'db.local/{"a":1}'
json: '{"id":0,"host":"db.local","options":{"a":1}}', '{"id":0,"host":"db.local","options":{"a":1}}'
compare: true, true
serialize: 'db.local/{"a":1}', 'db.local/{"a":1}'
reflection: 'db.local', 'db.local'
initialize: 'db.local/{"a":1}', 'db.local/{"a":1}'
what the object looks like meanwhile
int(8)
bool(true)
lazy ghost object(Service)#%d (1) {
  ["id"]=>
  int(20)
  ["options"]=>
  uninitialized(?array)
}
'half/[]' 'half/[]' 'half' 'db.local/{"a":1}'
int(0)
