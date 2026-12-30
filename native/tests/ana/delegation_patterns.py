"""Offline conformance model only. No provider, process, credential lookup or network."""
import hashlib
import json
from pathlib import Path

from jsonschema import Draft202012Validator as Validator, ValidationError

ROOT = Path(__file__).resolve().parents[3] / 'spec/data/delegation-sessions'


def unique(pairs):
    if len(dict(pairs)) != len(pairs):
        raise ValueError('duplicate JSON key')
    return dict(pairs)


def read(name):
    return json.loads((ROOT / name).read_text(encoding='utf-8'), object_pairs_hook=unique)


def digest(value):
    raw = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':'))
    return hashlib.sha256(raw.encode()).hexdigest()


SCHEMA = read('schema.json')
Validator.check_schema(SCHEMA)
POLICY = read('policy.json')
PINS = read('pins.json')
CHECK = {key: Validator({'$defs': SCHEMA['$defs'], '$ref': '#/$defs/' + key})
         for key in ('pattern', 'request', 'access', 'event')}


def catalog():
    names = sorted(SCHEMA['$defs']['patternId']['enum'])
    assert len(names) == 9 and names == sorted(PINS)
    for directory in ('patterns', 'sheets'):
        assert names == sorted(p.stem for p in (ROOT / directory).glob('*.json'))
    for name in names:
        row = read(f'patterns/{name}.json')
        CHECK['pattern'].validate(row)
        sheet = read(f'sheets/{name}.json')
        assert row['id'] == name and row['capability'] == 'session.' + name
        assert row['live'] is POLICY['enableLive'] is False
        assert row['support'] == ('authorized-input-only' if row['environment'] == 'hq' else 'disabled')
        assert sheet['group'] == 'delegation' and sheet['title'] == name
        review, job, *_ = sheet['definition']['states']
        assert review['decision']['expiresMs'] == 1000 * POLICY['decisionSeconds']
        assert review['result'] == dict(approved='dispatch', denied='stop', expired='stop')
        assert job['ask'] == 'session-run.start' and job['version'] == '1.0.0'
        pin = digest([row, POLICY, SCHEMA])
        assert PINS[name] == dict(definition=pin, sheet=digest(sheet))
        expected = dict(workflow=name, profile=name, version='1', definition=pin,
                        service='nexus', operation='launch', target='unbound')
        assert job['with'] == dict(item={'input': 'ticket'}, **{k: {'const': v} for k, v in expected.items()})
        yield row, sheet


def require(ok, why):
    if not ok:
        raise ValueError(why)


def synthetic(n):
    return f'ref-{n:032x}'


def sample(row, executor):
    req = dict(runId='run-a', requestId='request-a', attemptId='attempt-a',
               workerId='unit-a', epoch='epoch-a', executor=executor, pattern=row['id'],
               version=1, definitionHash=PINS[row['id']]['definition'], environmentRef=synthetic(1),
               modelRef=synthetic(2), provider=row['provider'], credentialRef=synthetic(3),
               approvalRef=synthetic(4), project='fixture', repositoryRef=synthetic(5),
               approvedSha='a'*40, inputRef=synthetic(6), budgetMicros=0,
               currency='USD', publication='private-only', expiresAt=2000)
    access = {k: req[k] for k in ('executor','workerId','environmentRef','modelRef','provider',
                                   'credentialRef','expiresAt','budgetMicros')}
    scopes = POLICY['requiredScopes'] + sorted(set(POLICY['operationScopes'].values()))
    if row['environment'] == 'cloud':
        scopes.append('publication.approved')
    access.update(bindingHash=digest(req), capability=row['capability'], environment=row['environment'],
                  scopes=scopes, connected=True, allowed=True)
    return req, access


def validate(row, req, grant, now):
    CHECK['request'].validate(req)
    CHECK['access'].validate(grant)
    require(req['pattern'] == row['id'] and req['definitionHash'] == PINS[row['id']]['definition']
            and req['version'] == row['version'] and req['provider'] == row['provider'], 'pin')
    require(grant['bindingHash'] == digest(req), 'changed request')
    require(grant['allowed'] and grant['connected'], 'permission or connection')
    require(now < req['expiresAt'] <= min(grant['expiresAt'], now+POLICY['deadlineSeconds']), 'expired')
    require(grant['capability'] == row['capability'] and grant['environment'] == row['environment'], 'route')
    require(all(req[k] == grant[k] for k in ('executor','workerId','provider','environmentRef',
                                               'credentialRef','modelRef')), 'substitution')
    needed = set(POLICY['requiredScopes'])
    if row['environment'] == 'cloud':
        needed.add('publication.approved')
    if req['budgetMicros']:
        needed.add('cost.approved')
    require(needed.issubset(grant['scopes']) and req['budgetMicros'] <= grant['budgetMicros'], 'scope')


def live_preflight(row, req, grant):
    validate(row, req, grant, 1000)
    require(POLICY['enableLive'] and row['live'] and row['readiness'] == 'verified', 'not_verified')
    raise ValueError('unsupported')  # this fixture never dispatches


class Replay:
    """Replay a trusted, synthetic log. Authenticated peer and Cr checks belong outside JSON."""
    def __init__(self, row, req, grant):
        validate(row, req, grant, 1000)
        self.row, self.req, self.grant = row, req, grant
        self.log = []
        self.state = 'reserved'
        self.session = self.turn = self.before_loss = None
        self.pending_until = 0
        self.inputs = {req['inputRef']}
        self.direct_unsupported = False  # trusted observation, never taken from request data
        self.turns = set()

    def apply(self, event):
        CHECK['event'].validate(event)
        seq = event['seq']
        if seq <= len(self.log):
            require(self.log[seq-1] == event, 'changed replay')
            return self.state
        kind = event['kind']
        dest = POLICY['states'][self.state].get(kind)
        require(dest and seq == len(self.log)+1, 'gap or illegal transition')
        require(event['bindingHash'] == digest(self.req) and
                all(event[k] == self.req[k] for k in ('requestId','attemptId','workerId','epoch',
                                                       'runId','provider','modelRef')), 'wrong source')
        now = event['observedAt']
        require(now >= (self.log[-1]['observedAt'] if self.log else 1000), 'old event')
        if kind == 'permit' or kind in POLICY['operationScopes']:
            validate(self.row, self.req, self.grant, now)
        if kind in POLICY['operationScopes']:
            require(POLICY['operationScopes'][kind] in self.grant['scopes'], 'operation scope')
        if kind in ('receipt','started','final','question','approve','inject','found','stopped'):
            require('sessionId' in event, 'missing session')
        if self.session and kind not in ('query','lost','expired'):
            require(event.get('sessionId') == self.session, 'wrong session')
        if kind in ('started','final','question','approve','inject'):
            require('turnId' in event, 'missing turn')
        if self.turn and kind != 'started' and kind not in ('query','lost','expired'):
            require(event.get('turnId') == self.turn, 'wrong turn')
        if kind != 'inject':
            require(not any(k in event for k in ('transport','inputRef','assistProofRef')), 'misplaced input')
        if kind == 'started':
            require(event['turnId'] not in self.turns, 'old turn')
        if kind == 'question':
            require('reason' in event, 'no question')
        if kind in ('approve','deny'):
            require('approvalRef' in event and now < self.pending_until, 'stale decision')
        require(('outputRef' in event) == (kind == 'final'), 'missing or premature result')
        if kind == 'inject':
            require(event.get('inputRef') and event['inputRef'] not in self.inputs, 'duplicate input')
            direct = event.get('transport') == 'direct'
            assist = (event.get('transport') == 'lictor' and 'assistProofRef' in event
                      and self.direct_unsupported and 'lictor.input' in self.grant['scopes']
                      and self.row['support'] == 'authorized-input-only')
            require((direct and not self.direct_unsupported) or assist, 'no input route')
        if kind == 'lost' or dest == 'unknown' and self.state != 'unknown':
            self.before_loss = self.state
        if dest == 'restore':
            dest = 'accepted' if self.before_loss == 'permitted' else self.before_loss
        if kind == 'question':
            self.pending_until = min(now+POLICY['decisionSeconds'], self.req['expiresAt'])
        if kind == 'inject':
            self.inputs.add(event['inputRef'])
        if kind in ('receipt','found'):
            self.session = event['sessionId']
        if kind == 'started':
            self.turn = event['turnId']
            self.turns.add(self.turn)
        self.log.append(event.copy())
        self.state = dest
        return dest


def event(run, kind, **override):
    data = {k: run.req[k] for k in ('requestId','runId','attemptId','workerId','epoch','provider','modelRef')}
    n = 1 + len(run.log)
    data.update(kind=kind, seq=n, observedAt=1000+n, bindingHash=digest(run.req), evidenceRef=synthetic(100+n))
    if run.session or kind in ('receipt','found','stopped'):
        data['sessionId'] = run.session or synthetic(20)
    if run.turn:
        data['turnId'] = run.turn
    if kind == 'started':
        data['turnId'] = synthetic(30+n)
    data.update(override)
    return data


def negative(fn, *args):
    try:
        fn(*args)
    except (ValueError, ValidationError):
        return
    raise AssertionError('invalid operation accepted')


def test(row, executor):
    req, access = sample(row, executor)
    negative(live_preflight, row, req, access)
    for change in [dict(approvedSha='b'*40),dict(credentialRef=synthetic(8)),dict(inputRef=synthetic(8)),
                   dict(workerId='other'),dict(version=2),dict(modelRef=synthetic(8)),dict(environmentRef=synthetic(8)),
                   dict(prompt='invalid'),dict(command='invalid'),dict(publication='public'),dict(budgetMicros=1)]:
        negative(validate,row,dict(req,**change),access,1000)
    for change in [dict(allowed=False),dict(scopes=[]),dict(connected=False),dict(expiresAt=1000),
                   dict(workerId='other'),dict(modelRef=synthetic(9)),dict(environmentRef=synthetic(9))]:
        negative(validate,row,req,dict(access,**change),1000)
    if row['environment']=='cloud':
        negative(validate,row,req,dict(access,scopes=POLICY['requiredScopes']),1000)
    paid = dict(req,budgetMicros=1)
    negative(validate,row,paid,dict(access,budgetMicros=1,bindingHash=digest(paid)),1000)
    run = Replay(row,req,access)
    def emit(kind, **fields):
        e = event(run,kind,**fields)
        state = run.apply(e)
        assert run.apply(e) == state and len(run.log) == e['seq']
        return state
    def reject(kind, **fields):
        negative(run.apply,event(run,kind,**fields))
    reject('started')
    assert emit('permit') == 'permitted'
    reject('permit')
    assert emit('lost') == 'unknown'
    reject('permit')
    emit('query')
    assert emit('found') == 'accepted'
    reject('final',outputRef=synthetic(45))
    emit('started')
    reject('final')
    for field in ('workerId','requestId','runId','attemptId','epoch','provider'):
        reject('final',outputRef=synthetic(47),**{field:'other'})
    for field in ('modelRef','sessionId','turnId'):
        reject('final',outputRef=synthetic(47),**{field:synthetic(99)})
    reject('final',seq=1000,outputRef=synthetic(47))
    emit('question',reason='permission')
    reject('approve')
    reject('approve',approvalRef=synthetic(12),observedAt=1900)
    access['allowed']=False
    reject('approve',approvalRef=synthetic(12))
    access['allowed']=True
    access['scopes'].remove('session.decide')
    reject('approve',approvalRef=synthetic(12))
    access['scopes'].append('session.decide')
    emit('approve',approvalRef=synthetic(12))
    emit('lost')
    restored = Replay(row,req,access)
    for item in run.log:
        restored.apply(item)
    run = restored
    assert emit('query') == 'unknown'
    reject('inject',transport='direct',inputRef=synthetic(51))
    assert emit('found') == 'running'
    reject('found')
    assert emit('final',outputRef=synthetic(40)) == 'answered'
    reject('inject',transport='lictor',inputRef=synthetic(51))
    access['scopes'].append('lictor.input')
    reject('inject',transport='lictor',inputRef=synthetic(51),assistProofRef=synthetic(42))
    run.direct_unsupported = True
    if row['support'] == 'disabled':
        reject('inject',transport='lictor',inputRef=synthetic(51),assistProofRef=synthetic(42))
    else:
        assisted = Replay(row,req,access)
        for item in run.log:
            assisted.apply(item)
        assisted.direct_unsupported=True
        assert assisted.apply(event(assisted,'inject',transport='lictor',inputRef=synthetic(51),
                                    assistProofRef=synthetic(42))) == 'next'
    run.direct_unsupported = False
    access['scopes'].remove('session.input')
    reject('inject',transport='direct',inputRef=synthetic(51))
    access['scopes'].append('session.input')
    emit('inject',transport='direct',inputRef=synthetic(51))
    reject('started',turnId=run.turn)
    emit('started')
    emit('final',outputRef=synthetic(41))
    reject('inject',transport='direct',inputRef=synthetic(51))
    assert emit('finish') == 'completed' and len(run.turns) == 2
    reject('permit')
    negative(run.apply,dict(run.log[0],evidenceRef=synthetic(99)))
    for steps, expected in [
        (['denied'],'refused'),(['expired'],'refused'),(['permit','receipt','failed'],'failed'),
        (['permit','receipt','started','cancel','lost','query','stopped'],'cancelled'),
        (['permit','receipt','started','expired','query'],'unknown')]:
        run = Replay(row,req,access)
        for step in steps:
            emit(step)
        assert run.state == expected
        reject('permit')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('run without -O')
    for pattern, _ in catalog():
        for role in POLICY['executors']:
            test(pattern, role)
        print(pattern['id'], 'synthetic parent + child OK, live refused')
