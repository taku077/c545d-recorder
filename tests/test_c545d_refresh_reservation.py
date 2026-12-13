"""Offline tamper checks using the guarded level-five trace from run 49127111387."""
import unittest

from c545d_worker_retained_readback_ci import audit_fifo_order, audit_refresh, audit_reservation, one


TRACE = (
    'C545D_POST_REJECT_PROVENANCE_NEGATIVE,control=1,proposed_mask=3,accepted=0,old_unchanged=1,spent=1,output_null=1,output_empty=1,new_admissions=0,publication=0',
    'C545D_STALE_EVIDENCE,reason=missing_packet,live_exact=1,extra=4,delta_ns=13591900,publication=0',
    'C545D_FINAL_WINDOW,pass=0,extra=4,post_packet=0,rows=2/2/5,elapsed_us=14718,publication=0',
    'C545D_FINAL_WINDOW,pass=1,extra=5,post_packet=1,rows=0/0/0,elapsed_us=62532,publication=0',
    'C545D_REFRESH_TRACE,pending=4,total=5,missing_ns=14511100,next_ns=60568400,spent=1,new_admissions=0,publication=0',
    'C545D_FINAL_RESERVATION,owner=1,stopped=0,epoch_same=1,ticket_same=1,within=1,elapsed_us=221434,reserved=1,publication=0',
    'C545D_FINAL_START,spent=1,extra=5,new_packet_ns=60568400,inferred=0,publication=0',
)


def check(rows):
    fresh = one(rows, r'C545D_FINAL_START,spent=1,extra=([1-6]),new_packet_ns=([1-9]\d*),inferred=0,publication=0')
    reservation = audit_reservation(rows, TRACE[0], fresh[0], 126247, 222503)
    audit_refresh(rows, TRACE[0], fresh, 3, reservation)


class RefreshTest(unittest.TestCase):
    def test_fifo_before_new_video(self):
        video = [f'C545D_VIDEO_ID_ADMITTED,generation=2,track={track},row={row},'
                 for row in range(3) for track in range(2)]
        for extra in range(1, 7):
            last = f'C545D_AUDIO_ID_ADMITTED,generation=2,row={extra+1},'
            with self.subTest(extra=extra):
                audit_fifo_order(video[:4] + [last] + video[4:], extra)
                # Missing audio, live video preemption, incomplete held video.
                for bad in (video, video[:5] + [last], video[1:4] + [last]):
                    with self.assertRaises(ValueError):
                        audit_fifo_order(bad, extra)

    def test_actual(self):
        check(TRACE)

    def test_reject(self):
        cases = [
            TRACE[:1] + TRACE[2:],
            TRACE[:2] + TRACE[3:4] + TRACE[2:3] + TRACE[4:],
            TRACE[:-1] + ('C545D_AUDIO_ID_ADMITTED,generation=2,x', TRACE[-1]),
            TRACE + (TRACE[-2],),
            TRACE[:-2] + TRACE[-1:],
        ]
        for old, new in (
            ('pending=4', 'pending=3'), ('14511100', '60568400'),
            ('total=5', 'total=7'), ('live_exact=1', 'live_exact=0'),
            ('epoch_same=1', 'epoch_same=0'), ('stopped=0', 'stopped=1'),
            ('221434', '240000'), ('ticket_same=1', 'ticket_same=0'),
            ('221434', '126246'), ('owner=1', 'owner=0'),
        ):
            cases.append(tuple(row.replace(old, new) for row in TRACE))
        for index, case in enumerate(cases):
            with self.subTest(index=index), self.assertRaises(ValueError):
                check(case)


if __name__ == '__main__':
    unittest.main()
