#include "water/WaterRawCopyReceipt.h"
#include <iostream>

int main() {
    using epi_sculpt::water::WaterRawCopyReceipt;
    unsigned checks=0;
    for(bool declared:{false,true})for(bool recorded:{false,true})for(bool submitted:{false,true}) {
        WaterRawCopyReceipt receipt{7,declared,recorded};
        if(receipt.readable(7)!=declared || receipt.readable(8))return 1;
        receipt.settle(submitted);
        if(receipt.accepted!=(recorded && submitted) || receipt.readable(8)!=receipt.accepted)return 2;
        // Duplicate/late cancellation cannot undo an accepted submission.
        receipt.settle(!submitted);
        if(receipt.accepted!=(recorded && submitted))return 3;
        ++checks;
    }
    WaterRawCopyReceipt deferred{9,true,false};
    deferred.settle(true);
    if(deferred.accepted || deferred.readable(9))return 4;
    deferred.recorded=true; // Late recording cannot retroactively certify settled work.
    if(deferred.readable(10))return 5;
    std::cout << "raw-copy acceptance: " << checks << " state combinations passed\n";
}
