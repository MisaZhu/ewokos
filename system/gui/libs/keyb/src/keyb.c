#include <keyb/keyb.h>
#include <ewoksys/kernel_tic.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>

#define KEY_REPEAT_TIMEOUT	50
#define KEY_HOLD_TIMEOUT	150
#define KEY_TIMER	        10000 //100 fps

#define KEY_MAX_ONE_TIME    6

typedef struct {
    uint8_t key, code;
    int state;
    int sm;
    uint64_t timer;
}key_state_t;

enum {
    KS_IDLE = 0,
    KS_HOLD,
    KS_REPEAT,
    KS_RELEASE
};

key_state_t _key_state[KEYB_EVT_MAX];

static key_state_t* match_key(uint8_t key, uint8_t code){
    for(size_t i = 0; i < sizeof(_key_state)/sizeof(key_state_t); i++){
        if(_key_state[i].key && (code ? _key_state[i].code == code : _key_state[i].key == key)){
            return &_key_state[i];
        }
    }

    for(size_t i = 0; i < sizeof(_key_state)/sizeof(key_state_t); i++){
        if(_key_state[i].key == 0){
            _key_state[i].key = key;
            _key_state[i].code = code;
            _key_state[i].sm = KS_IDLE;
            _key_state[i].timer = 0;
            _key_state[i].state = KEYB_STATE_PRESS;
            return &_key_state[i]; 
        }
    }
    return NULL;
}

static void update_key_state(uint8_t *keys, int size, int step){
    for(int i = 0; i+step <= size; i+=step){
        key_state_t *ks = match_key(keys[i], step == 2 ? keys[i+1] : 0);
        if(ks){
            ks->state = KEYB_STATE_PRESS; 
        }
    }		
}

static int key_state_machine(keyb_evt_t* evts, uint8_t num, uint8_t* codes){
    uint8_t n = 0;
    for(uint8_t i = 0;
            i < sizeof(_key_state)/sizeof(key_state_t) && n < num;
            i++){
        key_state_t *ks = &_key_state[i];
        
        if(ks->key == 0)
            continue;

        if(codes) codes[n] = ks->code;
        if(ks->state == KEYB_STATE_RELEASE){
            evts[n].key = ks->key;
            evts[n].state = KEYB_STATE_RELEASE;	
            ks->key = 0;
            ks->sm = KS_RELEASE;
            n++;
            continue;
        }

        switch(ks->sm){
            case KS_IDLE:
                evts[n].key = ks->key;
                evts[n].state = KEYB_STATE_PRESS;	
                ks->sm = KS_HOLD;
                ks->timer = kernel_tic_ms(0);
                n++;
                break;
            case KS_HOLD:
                if(kernel_tic_ms(0) - ks->timer > KEY_HOLD_TIMEOUT){
                    ks->timer = kernel_tic_ms(0);
                    ks->sm = KS_REPEAT;	
                }
                break;
            case KS_REPEAT:
                if(kernel_tic_ms(0) - ks->timer > KEY_REPEAT_TIMEOUT){
                    ks->timer = kernel_tic_ms(0);
                    if(codes) codes[n] = 0; /* local repeat, no physical transition */
                    evts[n].key = ks->key;
                    evts[n].state = KEYB_STATE_PRESS;	
                    n++;
                }
                break;
            default:
                ks->sm = KS_IDLE;
                break;
        }
        ks->state = KEYB_STATE_RELEASE;
    }	
    return n;
}

int keyb_read(int keyb_fd, keyb_evt_t* evts, uint8_t num) {
    uint8_t v[KEYB_EVT_MAX] = { 0 };
    int rd = read(keyb_fd, v, KEYB_EVT_MAX);
    update_key_state(v, rd, 1);
    return key_state_machine(evts, num, NULL);
}

int keyb_read_evdev(int fd, keyb_evt_t* evts, uint8_t num, uint8_t* codes) {
    uint8_t pairs[2*KEYB_EVT_MAX];
    int rd = read(fd, pairs, sizeof(pairs));
    if(rd < 0 || rd % 2) return 0;
    update_key_state(pairs, rd, 2);
    return key_state_machine(evts, num, codes);
}

int keyb_ctrl_value(int key){
    /* Standard ASCII control-code mapping, mirroring keyb_shift_value() and
       hid_keybd's do_ctrl(): Ctrl+a..Ctrl+z -> 0x01..0x1A, so Ctrl+c -> 0x03
       (SIGINT), Ctrl+d -> 0x04 (EOF), Ctrl+p -> 0x10, Ctrl+u -> 0x15, etc.
       Uppercase folds to the same codes; non-letters pass through unchanged. */
    if(key >= 'a' && key <= 'z')
        return key - 'a' + 1;
    if(key >= 'A' && key <= 'Z')
        return key - 'A' + 1;
    return key;
} 

int keyb_shift_value(int key){
    if(key >= 'a' && key <= 'z')
        return key + 'A' - 'a';

    switch(key){
        case '1': return '!';
        case '2': return '@';
        case '3': return '#';
        case '4': return '$';
        case '5': return '%';
        case '6': return '^';
        case '7': return '&';
        case '8': return '*';
        case '9': return '(';
        case '0': return ')';
        case '-': return '_';
        case '=': return '+';
        case '[': return '{';
        case ']': return '}';
        case '\\': return '|';
        case ';': return ':';
        case '\'': return '"';
        case ',': return '<';
        case '.': return '>';
        case '/': return '?';
        case '`': return '~';
    }
    return key;
}


#ifdef __cplusplus
}
#endif