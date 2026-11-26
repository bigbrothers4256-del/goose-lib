#include <iostream>
#include "goose.h"
#include "goose.cpp"
using namespace std;

int main(){
    int nam; 
    cout << "enter you number: ";
    cin >> nam;

    goose_on;
    if (nam == 23) {
        cout << "not bad";
    }else if (nam == 20) {
        cout << "thinking";
    }else if (nam >= 32) {
        cout << "not to big";
    }else if (nam <= 23) {
        cout << " not to smole";
    }else {
        cout << "not valid! trye again";
    }
    goose::reset();

    goose_off;
    return 0;
}