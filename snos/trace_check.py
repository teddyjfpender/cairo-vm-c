"""Independent post-execution comparison with the pinned RPC traces.

The RPC omits the execute subtree on a revert. Validate and fee transfer
calls are still present. Nothing from the traces is sent to the executor.
"""
from hashlib import sha256


def trace_digest(modern):
    """Fingerprint visible calls in receipt order for the 100-block window."""
    digest = sha256()
    phases = ((4, 'validate_invocation'), (5, 'execute_invocation'),
              (7, 'fee_transfer_invocation'))
    kinds = {'EXTERNAL': 1, 'CONSTRUCTOR': 2, 'L1_HANDLER': 3}
    delegates = {'CALL': 0, 'DELEGATE': 1}
    calls = inner = omitted = 0

    def number(n):
        digest.update(n.to_bytes(8, 'little'))

    def word(value):
        digest.update(int(value, 16).to_bytes(32, 'little'))

    def visit(call, phase, depth):
        nonlocal calls, inner
        if call['is_reverted'] is not False:
            raise ValueError('unexpected reverted call in visible trace')
        calls += 1
        inner += depth > 0
        number(phase)
        number(depth)
        number(kinds[call['entry_point_type']])
        number(delegates[call['call_type']])
        for field in ('caller_address', 'contract_address', 'entry_point_selector', 'class_hash'):
            word(call[field])
        for field in ('calldata', 'result'):
            number(len(call[field]))
            for value in call[field]:
                word(value)
        for child in call['calls']:
            visit(child, phase, depth + 1)

    for height in range(20061000, 20061100):
        item = modern[f'{height}.json']
        block = item['block']
        if block['block_number'] != height:
            raise ValueError('wrong trace block')
        for pair, trace in zip(block['transactions'], item['traces'], strict=True):
            receipt = pair['receipt']
            tx_hash = trace['transaction_hash']
            root = trace['trace_root']
            if tx_hash != receipt['transaction_hash'] or root['type'] != 'INVOKE':
                raise ValueError('wrong trace order or type')
            word(tx_hash)
            for phase, field in phases:
                call = root[field]
                if phase == 5 and receipt['execution_status'] == 'REVERTED':
                    if set(call) != {'revert_reason'}:
                        raise ValueError('unexpected reverted execution trace')
                    omitted += 1
                else:
                    visit(call, phase, 0)
    if (calls, inner, omitted) != (3340, 2313, 95):
        raise ValueError('incomplete trace coverage')
    return digest.hexdigest()
