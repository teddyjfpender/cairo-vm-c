// For the compilers before Cairo 2. The closing squash compares the keys as
// felts, which takes one of three paths for keys of 2^128 and more.
//
// In the code that 1.0.0-alpha.6 and alpha.7 wrote for that comparison, two
// constants are swapped and two cells are used again. So it fails on every VM
// for nearly all such keys. The second call of `pair` in expected.json has keys
// for which it works.
#[contract]
mod Keys {
    use dict::Felt252DictTrait;

    #[external]
    fn count(a: felt252, b: felt252, c: felt252) -> felt252 {
        let mut dict = Felt252DictTrait::new();
        let unknown = dict.get(a);
        dict.insert(a, 1);
        let old = dict.get(b);
        dict.insert(b, old + 10);
        let old = dict.get(c);
        dict.insert(c, old + 100);
        let old = dict.get(a);
        dict.insert(a, old + 1000);
        let old = dict.get(b);
        dict.insert(b, old + 10000);
        let sum = dict.get(a) + dict.get(b) * 1000000 + dict.get(c) * 1000000000000;
        dict.squash();
        sum + unknown
    }

    #[external]
    fn pair(a: felt252, b: felt252) {
        let mut dict = Felt252DictTrait::new();
        dict.insert(a, 1);
        dict.insert(b, 2);
        dict.squash();
    }
}
