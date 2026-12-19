( Demo block 40 for the microSD card: type 40 LOAD )
: LIST BLOCK 15 FOR CR 63 FOR 1 @+ SWAP EMIT NEXT NEXT DROP ;
: GREET   CR ." Hello from the microSD card " ;
GREET
