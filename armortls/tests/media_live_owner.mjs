// SPDX-License-Identifier: AGPL-3.0-or-later
// Test host only. Each enrolled fixture device has its own process and
// credential directory. Native processes exchange no private key material.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {once} from 'node:events';
import {join} from 'node:path';
import {createInterface} from 'node:readline';
function native(exe,root,account) {
    const proc=spawn(exe,[account,join(root,account)],{stdio:['pipe','pipe','inherit'],windowsHide:true});
    const output=createInterface({input:proc.stdout,crlfDelay:Infinity})[Symbol.asyncIterator]();
    const done=once(proc,'exit');
    let serial=Promise.resolve();
    function ask(line) {
        assert.ok(!/[\r\n]/.test(line) && line.length<4095);
        const work=serial.then(async()=>{
            proc.stdin.write(line+'\n');
            const reply=await output.next();
            if(reply.done) throw Error('Native owner exited');
            return reply.value;
        });
        serial=work.catch(()=>{});
        return work;
    }
    return {ask,ok:async(line)=>assert.equal(await ask(line),'ok'),
        async close(){await serial;proc.stdin.end();const [code]=await done;assert.equal(code,0);}};
}

export async function runLiveOwners(exe,root,room,alice,bob,alicePin,bobPin) {
    const peers=[{ws:alice,account:'alice',pin:alicePin,other:bob},{ws:bob,account:'bob',pin:bobPin,other:alice}];
    const daemons=[];
    const qt = process.env.ONYX_QT_SEAM === '1';
    try {
        for(const p of peers) {
            const n=p.n=native(exe,root,p.account);
            daemons.push(n);
            p.ws.send('IDENTITY ADD primary '+p.pin.signer+' '+p.pin.enroll);
            assert.equal(await p.ws.until(' :IDENTITY ADDED '),':localhost NOTICE '+p.ws.nick+' :IDENTITY ADDED label=primary');
            const add=await n.ask('DIRECTORY');
            assert.ok(add.startsWith('E2EEKEY ADD ogc1-'));
            p.device=add.split(' ')[2];
            p.ws.send(add);
            await p.ws.until(' :E2EEKEY ADDED ');
        }
        for(const p of peers){
            const n=p.n;
            await n.ok('START');
            p.expired=new Promise(resolve=>{
                p.timer=setTimeout(async()=>{if(p.active)resolve(await n.ask('EXPIRE'));},30100);
            });
            assert.equal(await n.ask('OFFER'),'ERR AuthorityPending');
            p.actions=[];p.active=true;p.seq=0;
            p.ws.observe(line=>{
                if(!p.active)return;
                const result=n.ask('AUTHLINE '+(++p.seq)+' '+line);
                p.actions.push(result);
                const fields=line.split(' ');
                if(fields[0]!==':localhost'||fields[1]!=='EVENT'||fields[2]!==p.ws.nick||fields[3]!=='MEDIA'||fields[5]?.toLowerCase()!==room.toLowerCase())return;
                if(fields[4]==='E2EE-GROUPKEY' && fields[6]===p.other.nick && fields[8]===p.ws.nick) p.appliedWrap=n.ask('KEY '+line);
                if(fields[4]==='MACKEY')p.actions.push(n.ask('MAC '+line));
            },()=>{if(p.active)p.actions.push(n.ask('CLOSE'));});
            for(const end of [' CAP ',' 819 ',' 318 ',' :IDENTITY END ',' :E2EEKEY END ',' 318 ',' :IDENTITY END ',' :E2EEKEY END ',' MEDIA ROSTER-END ']){
                const request=await n.ask('NEXT');
                assert.ok(!request.startsWith('ERR '),'query failed before '+end+': '+request);
                p.ws.send(request);
                await p.ws.until(end);
                const results=await Promise.all(p.actions.splice(0));
                assert.ok(results.every(r=>r==='ok'),'authority snapshot '+end.trim()+' failed: '+results.filter(r=>r!=='ok').join(','));
            }
            await n.ok('MAC '+p.ws.keyEvent);
            const [attachment,wire]= (await n.ask('OFFER')).split(' ');
            assert.match(attachment,/^[A-Za-z0-9_-]{22}$/);
            assert.match(wire,/^[A-Za-z0-9+/]+=*$/);
            Object.assign(p,{attachment,wire});
        }
        const [a,b]=peers;
        for(const [sender,recipient] of [[a,b],[b,a]]) {
            // Explicit fixture confirmation on the local control pipe,
            // independent of the receiver's incoming IRCX event.
            await recipient.n.ok('CONFIRM '+sender.attachment);
            sender.ws.send('MEDIA E2EE-HANDSHAKE '+room+' :'+sender.wire);
            const line=await recipient.ws.until(' MEDIA E2EE-HANDSHAKE '+room+' '+sender.ws.nick+' :');
            assert.equal(await recipient.n.ask('ADMIT '+line.replace(':localhost ',':localhost!peer@host ')),'ERR WrongEvent');
            await recipient.n.ok('ADMIT '+line);
        }
        async function rotate() {
            const cmd=await a.n.ask('ROTATE');
            assert.ok(cmd.startsWith('MEDIA E2EE-GROUPKEY '+room+' '));
            a.ws.send(cmd);
            const wrapped=await b.ws.until(' MEDIA E2EE-GROUPKEY ');
            assert.ok((await b.n.ask('KEY '+wrapped.replace(' EVENT '+b.ws.nick+' ',' EVENT '+a.ws.nick+' '))).startsWith('ERR '));
            assert.equal(await b.appliedWrap,'ok');
            b.appliedWrap=undefined;
        }
        async function transmit(from,to,content,kind='audio') {
            await from.n.ok('QUEUE '+kind+' '+content);
            const outgoing=Buffer.from(await from.n.ask('SEND'),'base64');
            from.ws.send(outgoing);
            const received=await to.ws.receiveBinary();
            assert.ok(outgoing.equals(received));
            await to.n.ok('RECEIVE '+received.toString('base64'));
            return received;
        }
        await rotate();
        if(qt) await a.n.ok('BOUNDS');
        const old=await transmit(a,b,'fresh native epoch one');
        await b.n.ok('PLAY fresh native epoch one');
        assert.equal(await b.n.ask('RECEIVE '+old.toString('base64')),'ERR Replay');
        await transmit(b,a,'opposite direction before rotation');
        await a.n.ok('PLAY opposite direction before rotation');
        await transmit(a,b,'synthetic video keyframe','video');
        await b.n.ok('PLAY synthetic video keyframe');
        await transmit(b,a,'reverse synthetic video','video');
        await a.n.ok('PLAY reverse synthetic video');
        if(qt) await a.n.ok('PARK');
        await rotate();
        if(qt) await a.n.ok('CHECKSTALE');
        const stale=await b.n.ask('RECEIVE '+old.toString('base64'));
        assert.equal(stale,'ERR SignatureVerificationFailed');
        await transmit(b,a,'queued speech before departure');
        await a.n.ok('QUEUE audio pending outgoing');
        if(qt) await a.n.ok('PARKOUTPUTS');
        else assert.equal(await a.n.ask('TOPOLOGY :localhost!u@peer EVENT MediaAlice MEDIA LEAVE '+room+' MediaBob'),'ERR WrongEvent');
        const ending=process.env.ONYX_FIXTURE_ENDING;
        if(ending==='cap'||ending==='policy'){
            const capability=ending==='cap';
            a.ws.send(capability?'CAP REQ :-account-notify':'PROP '+room+' encryption-policy :required');
            const change=await a.ws.until(capability?' ACK ':'encryption-policy :required');
            const outcomes=await Promise.all(a.actions);
            if(capability) assert.ok(outcomes.includes('ERR AuthorityChanged'));
            else {
                assert.equal(change,':localhost 818 '+a.ws.nick+' '+room+' encryption-policy :required');
                assert.ok(outcomes.includes('ERR UnexpectedProof'));
            }
            assert.equal(await a.n.ask('PLAY'),'ERR StaleGeneration');
            assert.equal(await a.n.ask('SEND'),'ERR StaleGeneration');
            if(qt) await a.n.ok('CHECKSTOP');
            console.log(capability?'A real capability withdrawal retired pending media.':'A real room encryption-policy change retired pending media.');
            return;
        }
        if(ending==='mute'){
            b.ws.send('MEDIA MUTE '+room+' voice');
            await a.ws.until(' MEDIA MUTE '+room+' '+b.ws.nick+' voice');
            assert.ok((await Promise.all(a.actions)).includes('ERR AuthorityChanged'));
            assert.equal(await a.n.ask('PLAY'),'ERR StaleGeneration');
            assert.equal(await a.n.ask('SEND'),'ERR StaleGeneration');
            if(qt) await a.n.ok('CHECKSTOP');
            console.log('An authenticated remote MUTE revoked queued playback and network output on the other physical connection.');
            return;
        }
        if(ending==='device'){
            b.ws.send('E2EEKEY DEL '+b.device);
            await b.ws.until(' :E2EEKEY DELETED ');
            assert.equal(await b.n.ask('QUEUE audio retired'),'ERR StaleGeneration');
            // Directory mutation is caller-only on the pinned daemon. The
            // peer can use its prior snapshot only until its monotonic lease.
            assert.equal(await a.expired,'retired');
            assert.equal(await a.n.ask('PLAY'),'ERR StaleGeneration');
            assert.equal(await a.n.ask('SEND'),'ERR StaleGeneration');
            if(qt) await a.n.ok('CHECKSTOP');
            console.log('Real device retirement stopped the local owner. The remote owner expired pending playback and send at its own 30-second deadline.');
            return;
        }
        await b.n.ok('QUEUE video local pending');
        if(qt) await b.n.ok('RACESTOP');
        assert.equal(await b.n.ask('CLOSE'),'retired');
        assert.equal(await b.n.ask('SEND'),'ERR StaleGeneration');
        b.ws.send('MEDIA LEAVE '+room);
        await a.ws.until(' MEDIA LEAVE '+room+' '+b.ws.nick);
        assert.ok((await Promise.all(a.actions)).includes('ERR AuthorityChanged'));
        assert.equal(await a.n.ask('PLAY'),'ERR StaleGeneration');
        assert.equal(await a.n.ask('SEND'),'ERR StaleGeneration');
        assert.equal(await a.n.ask('QUEUE audio after removal'),'ERR StaleGeneration');
        if(qt) {
            await a.n.ok('CHECKSTOP');
            await b.n.ok('AFTERDELETE');
        }
        // Previously authenticated ciphertext cannot revive the retired owner.
        const late=await a.n.ask('RECEIVE '+old.toString('base64'));
        assert.equal(late,'ERR StaleGeneration');
        a.ws.send('MEDIA ROSTER '+room);
        const row=await a.ws.until(' MEDIA ROSTER ');
        assert.ok(row.includes(' '+a.ws.nick+' voice,video '));
        assert.equal(await a.ws.until(' MEDIA ROSTER-END '),':localhost EVENT '+a.ws.nick+' MEDIA ROSTER-END '+room+' count=1');
        if(qt) console.log('Two Qt owner endpoints passed bounded producer queues, delayed generation-stamped wakeups, cross-thread in-flight cancellation and post-destruction rejection. Node owned the real verified WSS transport.');
        console.log('Two live native owners confirmed the two-person server roster, independent attachment and device pins, exchanged fresh signed offers and two live group epochs, and decoded synthetic Cadence audio and video in both directions (960 samples or 4,800 pixels per frame). Real media departure retired pending network and playback receipts.');
    } finally {
        for(const p of peers){p.active=false;clearTimeout(p.timer);p.ws.observe(undefined,undefined);}
        await Promise.all(daemons.map(n=>n.close()));
    }
}
